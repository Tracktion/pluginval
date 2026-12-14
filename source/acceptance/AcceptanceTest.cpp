/*==============================================================================

  Copyright 2018 by Tracktion Corporation.
  For more information visit www.tracktion.com

   You may also use this code under the terms of the GPL v3 (see
   www.gnu.org/licenses).

   pluginval IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
   EXPRESSED OR IMPLIED, INCLUDING MERCHANTABILITY AND FITNESS FOR PURPOSE, ARE
   DISCLAIMED.

 ==============================================================================*/

#include "AcceptanceTest.h"
#include "../TestUtilities.h"

#include <juce_audio_formats/juce_audio_formats.h>

#define XXH_INLINE_ALL
#include <xxhash.h>

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

namespace acceptance
{

//==============================================================================
namespace
{
    juce::String archString()
    {
       #if defined (__aarch64__) || defined (_M_ARM64)
        return "arm64";
       #elif defined (__x86_64__) || defined (_M_X64)
        return "x86_64";
       #else
        return "unknown";
       #endif
    }

    //==============================================================================
    /** A fixed-tempo transport whose position advances with the render. Constructed
        from the config's playhead block and pointed at the plugin for the duration
        of the render; setSamplePosition() is called before each processBlock. */
    class FixedPlayHead : public juce::AudioPlayHead
    {
    public:
        FixedPlayHead (const TestConfig::PlayheadConfig& config, double sr)
            : cfg (config), sampleRate (sr)
        {
        }

        void setSamplePosition (juce::int64 sample) noexcept   { currentSample = sample; }

        juce::Optional<PositionInfo> getPosition() const override
        {
            const double seconds = (double) currentSample / sampleRate;

            // PPQ is measured in quarter notes; a bar is numerator * (4/denominator) of them.
            const double quarterNotesPerBar = cfg.timeSigNumerator * 4.0 / cfg.timeSigDenominator;
            const double ppq = cfg.startPpq + seconds * (cfg.bpm / 60.0);

            PositionInfo info;
            info.setBpm (cfg.bpm);
            info.setTimeSignature (TimeSignature { cfg.timeSigNumerator, cfg.timeSigDenominator });
            info.setTimeInSamples (currentSample);
            info.setTimeInSeconds (seconds);
            info.setPpqPosition (ppq);
            info.setPpqPositionOfLastBarStart (std::floor (ppq / quarterNotesPerBar) * quarterNotesPerBar);
            info.setIsPlaying (true);
            return info;
        }

    private:
        const TestConfig::PlayheadConfig cfg;
        const double sampleRate;
        juce::int64 currentSample = 0;
    };

    //==============================================================================
    std::unique_ptr<juce::AudioPluginInstance> loadPlugin (juce::AudioPluginFormatManager& formatManager,
                                                           const juce::String& pathOrID,
                                                           double sampleRate, int blockSize)
    {
        juce::KnownPluginList list;
        juce::OwnedArray<juce::PluginDescription> found;
        list.scanAndAddDragAndDroppedFiles (formatManager, juce::StringArray (pathOrID), found);

        if (found.isEmpty())
            throw std::runtime_error (("no plugin found at: " + pathOrID
                + " (missing/damaged binary, an incompatible format, or an AU not registered with macOS)").toStdString());

        juce::String error;
        auto instance = std::unique_ptr<juce::AudioPluginInstance> (
            formatManager.createPluginInstance (*found.getFirst(), sampleRate, blockSize, error));

        if (instance == nullptr)
            throw std::runtime_error (("failed to create plugin instance: " + error).toStdString());

        return instance;
    }

    //==============================================================================
    /** Deletes the plugin on the message thread, as hosts are expected to. */
    void deleteOnMessageThread (std::unique_ptr<juce::AudioPluginInstance> instance)
    {
        callOnMessageThreadAndWait ([&] { instance.reset(); });
    }

    /** Owns the plugin for the duration of the render. On the way out (including
        when an exception unwinds the render) it detaches the playhead, releases
        resources if the plugin was prepared and deletes it on the message thread. */
    struct PluginLifetime
    {
        ~PluginLifetime()
        {
            if (instance == nullptr)
                return;

            // Can be called while an exception unwinds the render, so nothing may escape
            try
            {
                instance->setPlayHead (nullptr);

                if (prepared)
                    callReleaseResourcesOnMessageThreadIfVST3 (*instance);

                deleteOnMessageThread (std::move (instance));
            }
            catch (...)
            {
                std::cout << "!!! WARNING: The plugin threw an exception while being released" << std::endl;
            }
        }

        std::unique_ptr<juce::AudioPluginInstance> instance;
        bool prepared = false;
    };

    //==============================================================================
    juce::MemoryBlock loadStateFile (const juce::File& file, const char* key)
    {
        if (! file.existsAsFile())
            throw std::runtime_error ((juce::String (key) + " not found: " + file.getFullPathName()).toStdString());

        juce::MemoryBlock data;
        file.loadFileAsData (data);
        return data;
    }

    void applyState (juce::AudioPluginInstance& instance, const TestConfig& config)
    {
        // Binary state first (the full plugin state), then the parameter map as
        // overrides (see the precedence rule in the spec).
        if (const auto stateFile = config.getStateFile(); stateFile != juce::File())
            callSetStateInformationOnMessageThreadIfVST3 (instance, loadStateFile (stateFile, "state.file"));

        // A .vstpreset isn't a JUCE state blob, so it goes through the VST3 SDK's
        // preset loader rather than setStateInformation (which would ignore it).
        if (const auto presetFile = config.getStateVstPresetFile(); presetFile != juce::File())
        {
            const auto preset = loadStateFile (presetFile, "state.vstpreset");
            auto* client = instance.getVST3Client();

            if (client == nullptr)
                throw std::runtime_error ("state.vstpreset can only be used with a VST3 plugin");

            bool loaded = false;
            callOnMessageThreadAndWait ([&] { loaded = client->setPreset (preset); });

            if (! loaded)
                throw std::runtime_error (("the plugin rejected the state.vstpreset file: " + presetFile.getFullPathName()).toStdString());
        }

        // An .aupreset is the AU's ClassInfo property list, which is exactly what
        // the AU host's setStateInformation restores.
        if (const auto presetFile = config.getStateAuPresetFile(); presetFile != juce::File())
        {
            const auto preset = loadStateFile (presetFile, "state.aupreset");

            if (instance.getAudioUnitClient() == nullptr)
                throw std::runtime_error ("state.aupreset can only be used with an Audio Unit plugin");

            instance.setStateInformation (preset.getData(), (int) preset.getSize());
        }

        for (const auto& [key, value] : config.stateParameters)
        {
            const juce::String name (key);
            juce::AudioProcessorParameter* match = nullptr;

            if (name.containsOnly ("0123456789") && name.isNotEmpty())
            {
                match = instance.getParameters()[name.getIntValue()];
            }
            else
            {
                // Match the format's parameter ID, then the display name (both
                // case-insensitively). Hosted parameters are HostedParameters, whose
                // ID is the format's own (e.g. an LV2 symbol), not the JUCE paramID.
                for (auto* p : instance.getParameters())
                {
                    if (auto* hosted = dynamic_cast<juce::AudioPluginInstance::HostedParameter*> (p))
                        if (hosted->getParameterID().equalsIgnoreCase (name))
                        {
                            match = p;
                            break;
                        }

                    if (p->getName (512).equalsIgnoreCase (name))
                    {
                        match = p;
                        break;
                    }
                }
            }

            if (match == nullptr)
                throw std::runtime_error (("state.parameters: no parameter named or indexed \"" + name + "\"").toStdString());

            match->setValueNotifyingHost ((float) value);
        }
    }

    //==============================================================================
    struct AudioFileData
    {
        juce::AudioBuffer<float> buffer;
        double sampleRate = 0.0;
    };

    AudioFileData readWav (juce::AudioFormatManager& formatManager, const juce::File& file)
    {
        std::unique_ptr<juce::AudioFormatReader> reader (formatManager.createReaderFor (file));

        if (reader == nullptr)
            throw std::runtime_error (("could not read audio file: " + file.getFullPathName()).toStdString());

        if (reader->lengthInSamples > std::numeric_limits<int>::max())
            throw std::runtime_error (("audio file is too long: " + file.getFullPathName()).toStdString());

        const auto numSamples = (int) reader->lengthInSamples;
        AudioFileData data { juce::AudioBuffer<float> ((int) reader->numChannels, numSamples), reader->sampleRate };

        if (! reader->read (&data.buffer, 0, numSamples, 0, true, true))
            throw std::runtime_error (("failed reading audio file: " + file.getFullPathName()).toStdString());

        return data;
    }

    void writeFloatWav (const juce::File& file, const juce::AudioBuffer<float>& buffer, double sampleRate)
    {
        file.getParentDirectory().createDirectory();
        file.deleteFile();

        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());

        if (stream == nullptr)
            throw std::runtime_error (("could not open for writing: " + file.getFullPathName()).toStdString());

        juce::WavAudioFormat wav;
        const auto options = juce::AudioFormatWriterOptions()
                                 .withSampleRate (sampleRate)
                                 .withNumChannels (buffer.getNumChannels())
                                 .withBitsPerSample (32)
                                 .withSampleFormat (juce::AudioFormatWriterOptions::SampleFormat::floatingPoint);

        std::unique_ptr<juce::AudioFormatWriter> writer (wav.createWriterFor (stream, options));

        if (writer == nullptr)
            throw std::runtime_error (("could not create WAV writer for: " + file.getFullPathName()).toStdString());

        writer->writeFromAudioSampleBuffer (buffer, 0, buffer.getNumSamples());
    }

    //==============================================================================
    /** Builds a single MidiBuffer with events at absolute sample positions. */
    juce::MidiBuffer loadMidi (const juce::File& file, double sampleRate)
    {
        juce::FileInputStream stream (file);

        if (! stream.openedOk())
            throw std::runtime_error (("could not read MIDI file: " + file.getFullPathName()).toStdString());

        juce::MidiFile midiFile;

        if (! midiFile.readFrom (stream))
            throw std::runtime_error (("could not parse MIDI file: " + file.getFullPathName()).toStdString());

        midiFile.convertTimestampTicksToSeconds();

        juce::MidiBuffer buffer;

        for (int t = 0; t < midiFile.getNumTracks(); ++t)
            if (const auto* track = midiFile.getTrack (t))
                for (const auto* event : *track)
                {
                    // Meta events (tempo, track name, end of track...) are file
                    // structure, not MIDI to send to the plugin.
                    if (event->message.isMetaEvent())
                        continue;

                    const auto sample = (int) std::lround (event->message.getTimeStamp() * sampleRate);
                    buffer.addEvent (event->message, sample);
                }

        return buffer;
    }

    //==============================================================================
    juce::String toHex (XXH64_hash_t hash)
    {
        return juce::String::toHexString ((juce::int64) hash).paddedLeft ('0', 16);
    }

    /** XXH3 of a file's contents, or "missing" if it can't be read. */
    juce::String hashFile (const juce::File& file)
    {
        juce::MemoryBlock data;

        if (! file.loadFileAsData (data))
            return "missing";

        return toHex (XXH3_64bits (data.getData(), data.getSize()));
    }

    /** A hash of everything that determines the render apart from the plugin
        binary itself (which is what's under test). Paths are machine-specific,
        so they are left out: the input and state files are hashed by content
        instead, and the plugin and reference locations are dropped. */
    juce::String configHash (const TestConfig& config)
    {
        auto j = nlohmann::ordered_json {};
        to_json (j, config);
        j.erase ("plugin");
        j.erase ("reference");

        if (auto input = j.find ("input"); input != j.end())
        {
            if (input->contains ("audio")) (*input)["audio"] = hashFile (config.getInputAudioFile()).toStdString();
            if (input->contains ("midi"))  (*input)["midi"]  = hashFile (config.getInputMidiFile()).toStdString();
        }

        if (auto state = j.find ("state"); state != j.end())
        {
            if (state->contains ("file"))      (*state)["file"]      = hashFile (config.getStateFile()).toStdString();
            if (state->contains ("vstpreset")) (*state)["vstpreset"] = hashFile (config.getStateVstPresetFile()).toStdString();
            if (state->contains ("aupreset"))  (*state)["aupreset"]  = hashFile (config.getStateAuPresetFile()).toStdString();
        }

        const auto dump = j.dump();
        return toHex (XXH3_64bits (dump.data(), dump.size()));
    }
}

//==============================================================================
RenderedAudio renderPlugin (const TestConfig& config)
{
    const auto sampleRate = config.sampleRate;
    const auto blockSize = config.blockSize;   // validated by from_json

    juce::AudioPluginFormatManager formatManager;
   #if JUCE_VERSION >= 0x08000B
    juce::addDefaultFormatsToManager (formatManager);
   #else
    formatManager.addDefaultFormats();
   #endif

    // Declared before the plugin so it outlives it.
    std::unique_ptr<FixedPlayHead> playHead;

    PluginLifetime plugin;
    plugin.instance = loadPlugin (formatManager, config.getPluginPathOrID(), sampleRate, blockSize);
    auto& instance = plugin.instance;
    const auto description = instance->getPluginDescription();

    // 1. State (file then parameter overrides), applied before prepareToPlay.
    applyState (*instance, config);

    // 2. Input audio / MIDI (or silence).
    juce::AudioFormatManager audioFormats;
    audioFormats.registerBasicFormats();

    juce::AudioBuffer<float> inputAudio;
    if (const auto audioFile = config.getInputAudioFile(); audioFile != juce::File())
    {
        if (! audioFile.existsAsFile())
            throw std::runtime_error (("input.audio not found: " + audioFile.getFullPathName()).toStdString());

        auto data = readWav (audioFormats, audioFile);

        if (data.sampleRate != sampleRate)
            throw std::runtime_error (("input.audio sample rate (" + juce::String (data.sampleRate) + ") doesn't match sample_rate ("
                                       + juce::String (sampleRate) + "): " + audioFile.getFullPathName()).toStdString());

        inputAudio = std::move (data.buffer);
    }

    juce::MidiBuffer midi;
    if (const auto midiFile = config.getInputMidiFile(); midiFile != juce::File())
    {
        if (! midiFile.existsAsFile())
            throw std::runtime_error (("input.midi not found: " + midiFile.getFullPathName()).toStdString());

        midi = loadMidi (midiFile, sampleRate);
    }

    // 3. Render length.
    int numSamples = 0;
    if (config.renderDuration)
    {
        const auto samples = std::llround (*config.renderDuration * sampleRate);

        if (samples > std::numeric_limits<int>::max())
            throw std::runtime_error ("render_duration * sample_rate is too many samples");

        numSamples = (int) samples;
    }
    else if (inputAudio.getNumSamples() > 0)
        numSamples = inputAudio.getNumSamples();

    if (numSamples <= 0)
        throw std::runtime_error ("render_duration is required when there is no input.audio");

    // 4. Optional fixed transport for time-dependent plugins.
    if (config.playhead)
    {
        playHead = std::make_unique<FixedPlayHead> (*config.playhead, sampleRate);
        instance->setPlayHead (playHead.get());
    }

    // 5. Prepare and render block by block.
    callPrepareToPlayOnMessageThreadIfVST3 (*instance, sampleRate, blockSize);
    plugin.prepared = true;

    const int numInputChannels = instance->getTotalNumInputChannels();
    const int numOutputChannels = juce::jmax (1, instance->getTotalNumOutputChannels());
    const int channelsRequired = juce::jmax (numInputChannels, numOutputChannels);

    juce::AudioBuffer<float> output (numOutputChannels, numSamples);
    output.clear();

    juce::AudioBuffer<float> block (channelsRequired, blockSize);

    for (int pos = 0; pos < numSamples; pos += blockSize)
    {
        const int thisBlock = juce::jmin (blockSize, numSamples - pos);

        if (playHead != nullptr)
            playHead->setSamplePosition (pos);

        block.clear();

        // Copy the input audio slice into the block (silence past its end).
        for (int c = 0; c < juce::jmin (numInputChannels, inputAudio.getNumChannels()); ++c)
        {
            const int available = juce::jmax (0, juce::jmin (thisBlock, inputAudio.getNumSamples() - pos));
            if (available > 0)
                block.copyFrom (c, 0, inputAudio, c, pos, available);
        }

        juce::MidiBuffer blockMidi;
        blockMidi.addEvents (midi, pos, thisBlock, -pos);

        juce::AudioBuffer<float> proc (block.getArrayOfWritePointers(), channelsRequired, thisBlock);
        instance->processBlock (proc, blockMidi);

        for (int c = 0; c < numOutputChannels; ++c)
            output.copyFrom (c, pos, proc, c, 0, thisBlock);
    }

    return { std::move (output), sampleRate, blockSize, description };
}

//==============================================================================
TestResult runTest (const TestConfig& config, const RunOptions& options)
{
    const auto name = config.getName();

    try
    {
        const auto referenceFile = config.getReferenceFile();

        // Fail fast: without --record-missing, a missing reference is an error
        // (e.g. a golden file deleted or mis-pathed in CI must not silently pass).
        if (! referenceFile.existsAsFile() && ! options.recordMissing)
        {
            auto result = TestResult::makeError (name, "reference not found: " + referenceFile.getFullPathName()
                                                       + " (run with --record-missing to record it)");
            result.referenceFile = referenceFile;
            return result;
        }

        const auto rendered = renderPlugin (config);

        TestResult result;
        result.name = name;
        result.referenceFile = referenceFile;

        // Record mode: no reference yet -> write the float WAV + JSON sidecar.
        if (! referenceFile.existsAsFile())
        {
            writeFloatWav (referenceFile, rendered.buffer, rendered.sampleRate);

            nlohmann::json manifest;
            manifest["plugin"] = {
                { "name",         rendered.description.name.toStdString() },
                { "manufacturer", rendered.description.manufacturerName.toStdString() },
                { "version",      rendered.description.version.toStdString() },
                { "format",       rendered.description.pluginFormatName.toStdString() },
                { "uid",          rendered.description.createIdentifierString().toStdString() }
            };
            manifest["render"] = {
                { "sample_rate",    rendered.sampleRate },
                { "block_size",     rendered.blockSize },
                { "num_channels",   rendered.buffer.getNumChannels() },
                { "num_samples",    rendered.buffer.getNumSamples() },
                { "length_seconds", rendered.buffer.getNumSamples() / rendered.sampleRate }
            };
            manifest["pluginval_version"] = VERSION;
            manifest["config_hash"] = configHash (config).toStdString();
            manifest["created_on"] = {
                { "os",   juce::SystemStats::getOperatingSystemName().toStdString() },
                { "arch", archString().toStdString() },
                { "date", juce::Time::getCurrentTime().toISO8601 (true).toStdString() }
            };

            config.getReferenceSidecarFile().replaceWithText (manifest.dump (2));

            result.outcome = TestResult::Outcome::referenceCreated;
            return result;
        }

        // Compare mode: warn (don't fail) if the stored config hash differs.
        if (const auto sidecar = config.getReferenceSidecarFile(); sidecar.existsAsFile())
        {
            try
            {
                const auto manifest = nlohmann::json::parse (sidecar.loadFileAsString().toStdString());
                const auto currentHash = configHash (config).toStdString();

                if (manifest.contains ("config_hash")
                    && manifest["config_hash"].get<std::string>() != currentHash)
                {
                    std::cout << "  WARNING: reference was recorded from a different config (stale?): "
                              << sidecar.getFullPathName() << " (recorded " << manifest["config_hash"].get<std::string>()
                              << ", current " << currentHash << ")" << std::endl;
                }
            }
            catch (const std::exception&) { /* a malformed sidecar is non-fatal */ }
        }

        juce::AudioFormatManager formats;
        formats.registerBasicFormats();
        const auto referenceData = readWav (formats, referenceFile);
        const auto& reference = referenceData.buffer;

        if (referenceData.sampleRate != rendered.sampleRate)
            return TestResult::makeError (name, "reference sample rate (" + juce::String (referenceData.sampleRate)
                                                + ") doesn't match the render (" + juce::String (rendered.sampleRate) + "): "
                                                + referenceFile.getFullPathName());

        bool allPassed = true;

        const auto comparisonConfig = config.getComparison();

        for (auto it = comparisonConfig.begin(); it != comparisonConfig.end(); ++it)
        {
            const juce::String method (it.key());
            auto comparator = createComparator (method);

            if (comparator == nullptr)
                return TestResult::makeError (name, "unknown comparison method: " + method);

            const auto result2 = comparator->compare (reference, rendered.buffer, it.value());
            allPassed = allPassed && result2.passed;
            result.comparisons.emplace_back (method, result2);
        }

        result.outcome = allPassed ? TestResult::Outcome::passed : TestResult::Outcome::failed;

        // Never leave a diff from an earlier failure behind.
        config.getDiffFile().deleteFile();

        if (! allPassed)
        {
            // Write a diff WAV (output - reference) over the overlapping region.
            const int channels = juce::jmin (reference.getNumChannels(), rendered.buffer.getNumChannels());
            const int samples = juce::jmin (reference.getNumSamples(), rendered.buffer.getNumSamples());

            if (channels > 0 && samples > 0)
            {
                juce::AudioBuffer<float> diff (channels, samples);

                for (int c = 0; c < channels; ++c)
                {
                    diff.copyFrom (c, 0, rendered.buffer, c, 0, samples);
                    diff.addFrom (c, 0, reference, c, 0, samples, -1.0f);
                }

                const auto diffFile = config.getDiffFile();
                writeFloatWav (diffFile, diff, rendered.sampleRate);
                result.diffFile = diffFile;
            }
        }

        return result;
    }
    catch (const std::exception& e)
    {
        return TestResult::makeError (name, e.what());
    }
    catch (...)
    {
        return TestResult::makeError (name, "unknown exception");
    }
}

//==============================================================================
static void writeIncompleteReport (const juce::File& configFile, const RunOptions& options)
{
    report_writer::write (report_writer::makeIncomplete ("test", configFile.getFileNameWithoutExtension(),
                                                         "Test did not complete (crashed)"),
                          options.junitXmlFile, options.jsonResultsFile);
}

static TestResult loadAndRunTestFile (const juce::File& configFile, const RunOptions& options)
{
    std::vector<TestConfig> configs;

    try
    {
        configs = TestConfig::loadFromFile (configFile);
    }
    catch (const std::exception& e)
    {
        return TestResult::makeError (configFile.getFileNameWithoutExtension(), e.what());
    }

    if (configs.empty())
        return TestResult::makeError (configFile.getFileNameWithoutExtension(), "no test configs in file");

    // v1 runs the first entry only; the parser already accepts arrays for the
    // phase-2 multiplexing extension.
    if (configs.size() > 1)
        std::cout << "Note: " << configs.size() << " configs found; v1 runs the first only." << std::endl;

    auto& config = configs.front();

    if (! options.pluginOverride.empty())
        config.plugin = options.pluginOverride;

    if (config.plugin.empty())
        return TestResult::makeError (config.getName(), "plugin is required (in the config, or via --plugin)");

    const auto startTime = juce::Time::getMillisecondCounterHiRes();
    auto result = runTest (config, options);
    result.durationSeconds = (juce::Time::getMillisecondCounterHiRes() - startTime) / 1000.0;
    return result;
}

static int reportResult (const TestResult& result, const RunOptions& options)
{
    // A report that was asked for but couldn't be written is a failure
    if (! reporter::report (result, options.junitXmlFile, options.jsonResultsFile))
    {
        std::cout << "*** FAILED: Unable to write the report file(s)" << std::endl;
        return 1;
    }

    return reporter::exitCode (result);
}

int runTestFile (const juce::File& configFile, const RunOptions& options)
{
    // Written up front so a crash can't leave a stale (or missing) report behind
    writeIncompleteReport (configFile, options);
    return reportResult (loadAndRunTestFile (configFile, options), options);
}

//==============================================================================
struct TestRunner::Watchdog  : private juce::Thread
{
    Watchdog (const juce::File& file, const RunOptions& opts)
        : Thread ("pluginval test watchdog"), configFile (file), options (opts)
    {
        startThread (juce::Thread::Priority::low);
    }

    ~Watchdog() override
    {
        finished.signal();
        stopThread (5000);
    }

    /** Called by the test thread before it writes the final report. Returns
        false if the timeout got there first, in which case the watchdog is
        writing the timed-out report and is about to end the process.
    */
    bool claimReport()
    {
        finished.signal();
        return ! reportClaimed.exchange (true);
    }

private:
    const juce::File configFile;
    const RunOptions options;
    juce::WaitableEvent finished;
    std::atomic<bool> reportClaimed { false };

    void run() override
    {
        if (finished.wait ((double) options.timeoutMs))
            return;

        // The test finished in the moment before the timeout and is writing its
        // own report, so let it complete normally
        if (reportClaimed.exchange (true))
            return;

        // The worker is stuck in a plugin call that can't be interrupted, so
        // report the failure and end the process.
        auto result = TestResult::makeError (configFile.getFileNameWithoutExtension(),
                                             "timed out after " + juce::RelativeTime::milliseconds (options.timeoutMs).getDescription());
        result.durationSeconds = (double) options.timeoutMs / 1000.0;
        reporter::report (result, options.junitXmlFile, options.jsonResultsFile);
        std::cout << std::flush;
        std::_Exit (reporter::exitCode (result));
    }
};

//==============================================================================
TestRunner::TestRunner (const juce::File& file, const RunOptions& opts, std::function<void (int)> callback)
    : Thread ("pluginval test"),
      configFile (file),
      options (opts),
      onComplete (std::move (callback))
{
    jassert (onComplete);

    // Written up front so a crash can't leave a stale (or missing) report
    // behind. Done before the watchdog starts so it can't overwrite a timeout.
    writeIncompleteReport (configFile, options);

    if (options.timeoutMs > 0)
        watchdog = std::make_unique<Watchdog> (configFile, options);

    startThread();
}

TestRunner::~TestRunner()
{
    stopThread (5000);
    watchdog.reset();
}

void TestRunner::run()
{
    const auto result = loadAndRunTestFile (configFile, options);

    // If the watchdog has already claimed the report it writes it and ends the
    // process, so don't write over it
    const auto exitCode = (watchdog == nullptr || watchdog->claimReport()) ? reportResult (result, options) : 1;

    juce::MessageManager::callAsync ([callback = onComplete, exitCode] { callback (exitCode); });
}

} // namespace acceptance
