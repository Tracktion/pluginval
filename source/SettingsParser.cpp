/*==============================================================================

  Copyright 2018 by Tracktion Corporation.
  For more information visit www.tracktion.com

   You may also use this code under the terms of the GPL v3 (see
   www.gnu.org/licenses).

   pluginval IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
   EXPRESSED OR IMPLIED, INCLUDING MERCHANTABILITY AND FITNESS FOR PURPOSE, ARE
   DISCLAIMED.

 ==============================================================================*/

// CLI11 must be included before the JUCE headers: on Linux JUCE pulls in the X11
// headers (JUCE_GUI_BASICS_INCLUDE_XHEADERS), which #define Success/None/Bool/etc.
// and would clash with CLI11's CLI::ExitCodes::Success enumerator.
#include <CLI/CLI.hpp>

#include "SettingsParser.h"
#include "SettingsSerializer.h"

#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace settings_parser
{
    juce::String systemEnv (const juce::String& name)
    {
        return juce::SystemStats::getEnvironmentVariable (name, {});
    }

    juce::String getVersionString()
    {
        return juce::String ("pluginval") + " - " + VERSION;
    }

    //==============================================================================
    namespace
    {
        bool isPluginArgument (const juce::String& arg)
        {
            juce::AudioPluginFormatManager formatManager;
           #if JUCE_VERSION >= 0x08000B
            juce::addDefaultFormatsToManager (formatManager);
           #else
            formatManager.addDefaultFormats();
           #endif

            for (auto format : formatManager.getFormats())
                if (format->fileMightContainThisPluginType (arg))
                    return true;

            // The above checks the file exists, which isn't what we want for CLI parsing
            if (auto f = juce::File::createFileWithoutCheckingPath (arg);
                f.hasFileExtension (".vst3")
               #if JUCE_PLUGINHOST_VST
                || f.hasFileExtension (".dll")
               #endif
                )
                return true;

            return false;
        }

        juce::String valueForOption (const juce::StringArray& tokens, juce::StringRef option)
        {
            const juce::String prefix = juce::String (option) + "=";

            for (int i = 0; i < tokens.size(); ++i)
            {
                if (tokens[i] == option)
                    return i + 1 < tokens.size() ? tokens[i + 1] : juce::String();

                if (tokens[i].startsWith (prefix))
                    return tokens[i].substring (prefix.length());
            }

            return {};
        }

        /** Returns every value supplied for an option, in command-line order. */
        juce::StringArray allValuesForOption (const juce::StringArray& tokens, juce::StringRef option)
        {
            juce::StringArray out;
            const juce::String prefix = juce::String (option) + "=";

            for (int i = 0; i < tokens.size(); ++i)
            {
                if (tokens[i] == option)
                {
                    if (i + 1 < tokens.size())
                        out.add (tokens[i + 1]);
                }
                else if (tokens[i].startsWith (prefix))
                {
                    out.add (tokens[i].substring (prefix.length()));
                }
            }

            return out;
        }

        bool hasOption (const juce::StringArray& tokens, juce::StringRef option)
        {
            const juce::String prefix = juce::String (option) + "=";

            for (const auto& t : tokens)
                if (t == option || t.startsWith (prefix))
                    return true;

            return false;
        }

        juce::String decodeBase64 (const juce::String& b64)
        {
            juce::MemoryOutputStream mos;
            juce::Base64::convertFromBase64 (mos, b64);
            return mos.toString();
        }

        juce::String getFooterText()
        {
            return juce::SystemStats::getJUCEVersion() + "\n\n" + juce::String (
R"(Commands:
  validate [options] <plugin>   Validate the plugin at the given path or AU id (the default).
  run-tests                     Run the internal unit tests.
  strictness-help [level]       List all tests that run at the given strictness level.
  test [options] <config.json>  Run a deterministic acceptance (golden-file) test from a config.
                                  --record-missing  Record a missing reference and pass
                                                    (default: a missing reference fails).
                                  --timeout-ms <ms> Fail if the run takes longer than this
                                                    (default 30000, -1 to never time out).
                                  --junit-xml <file>    Write a JUnit XML report.
                                  --json-results <file> Write a JSON report.
                                  --plugin <plugin> Test this plugin path or AU id instead
                                                    of the one in the config.

The flat flags --validate <plugin>, --run-tests and --strictness-help [level] are
deprecated aliases for the commands above and will be removed in a future version.

Exit code:
  0 if all tests complete successfully
  1 if there are any errors

You can also specify any option as an environment variable by removing the prefix
dashes, converting internal dashes to underscores and capitalising, e.g.
    "--skip-gui-tests" -> "SKIP_GUI_TESTS=1"
    "--timeout-ms 30000" -> "TIMEOUT_MS=30000"
Precedence (lowest to highest): defaults, environment variables, --config, command-line options.
--config is repeatable; later files win per key.)");
        }

        std::string toEnvName (const std::string& longName)
        {
            return juce::String (longName).toUpperCase().replace ("-", "_").toStdString();
        }

        /** Loads one --config JSON file. */
        nlohmann::json loadConfigFile (const juce::String& path)
        {
            const juce::File file (path);

            if (! file.existsAsFile())
                throw std::runtime_error (("--config file not found: " + path).toStdString());

            return nlohmann::json::parse (file.loadFileAsString().toStdString());
        }

        /** Registers every option, bound to s. No ->envname(): the environment is a
            separate, lower-precedence layer (see parseTokens). */
        void configureApp (CLI::App& app, PluginvalSettings& s)
        {
            app.set_version_flag ("--version", getVersionString().toStdString());
            app.footer (getFooterText().toStdString());

            // Accepted so the CLI parse doesn't error on --config; the values are
            // handled manually (repeatable, inline-or-file) in parseTokens.
            app.add_option_function<std::vector<std::string>> ("--config",
                [] (const std::vector<std::string>&) {},
                "Path to a JSON settings file. Repeatable; later files win per key.")->take_all();

            app.add_option ("--validate", s.validatePath, "Validates the plugin at the given path (or AU id).");
            // The new canonical form: "pluginval validate <plugin>". Bound to the
            // same member as --validate; whichever is supplied sets the path.
            app.add_option ("plugin", s.validatePath, "Plugin path or AU id to validate.");
            app.add_option ("--strictness-level", s.strictnessLevel, "Strictness level 1-10 (default 5).");
            app.add_option ("--timeout-ms", s.timeoutMs, "Test timeout in ms (default 30000, -1 to never timeout).");
            app.add_option ("--repeat", s.numRepeats, "Number of times to repeat the tests.");
            app.add_flag ("--randomise", s.randomiseTestOrder, "Run the tests in a random order per repeat.");
            app.add_flag ("--verbose", s.verbose, "Output additional logging information.");
            app.add_flag ("--skip-gui-tests", s.skipGuiTests, "Avoid tests that create GUI windows (for headless CI).");
            app.add_option ("--sample-rates", s.sampleRates, "Comma-separated sample rates (default 44100,48000,96000).")->delimiter (',');
            app.add_option ("--block-sizes", s.blockSizes, "Comma-separated block sizes (default 64,128,256,512,1024).")->delimiter (',');
            app.add_option ("--data-file", s.dataFile, "Path to a data file tests can use to configure themselves.");
            app.add_option ("--output-dir", s.outputDir, "Directory in which to write the log files.");
            app.add_option ("--output-filename", s.outputFilename, "Filename to write logs into.");
            app.add_option ("--junit-xml", s.junitXml, "File to write a JUnit XML report to.");
            app.add_option ("--json-results", s.jsonResults, "File to write a JSON report to.");

            app.add_option_function<std::string> ("--disabled-tests",
                [&s] (const std::string& v) { s.disabledTests = settings_serializer::disabledTestsToList (juce::String (v)); },
                "Comma-separated test names, or a path to a file listing them.");

            app.add_option_function<std::string> ("--random-seed",
                [&s] (const std::string& v)
                {
                    try { s.randomSeed = settings_serializer::parseRandomSeed (juce::String (v)); }
                    catch (const std::exception& e) { throw CLI::ValidationError ("--random-seed", e.what()); }
                },
                "Random seed (hex 0x.. or int) for replicable test runs.");

            app.add_option ("--rtcheck", s.realtimeCheck, "Real-time safety checks: disabled, enabled or relaxed.")
               ->transform (CLI::CheckedTransformer (std::map<std::string, RealtimeCheck> {
                    { "disabled", RealtimeCheck::disabled },
                    { "enabled",  RealtimeCheck::enabled  },
                    { "relaxed",  RealtimeCheck::relaxed  } }, CLI::ignore_case));
        }

        /** Builds a synthetic argv from the environment by deriving an env-var name
            from each registered option (e.g. --strictness-level -> STRICTNESS_LEVEL).
            CLI11 then parses and coerces it like any other argument. */
        std::vector<std::string> buildEnvArgv (const CLI::App& app, const EnvProvider& env)
        {
            std::vector<std::string> argv { "pluginval" };

            for (const auto* opt : app.get_options())
            {
                const auto& lnames = opt->get_lnames();

                if (lnames.empty())
                    continue;

                const auto& lname = lnames.front();

                // Skip the meta options that shouldn't be environment-driven.
                if (lname == "help" || lname == "version" || lname == "config" || lname == "validate")
                    continue;

                if (const auto value = env (juce::String (toEnvName (lname))); value.isNotEmpty())
                    argv.push_back ("--" + lname + "=" + value.toStdString()); // works for flags too (--flag=1/0)
            }

            return argv;
        }

        /** Runs one parse pass. Returns an exit code if the parse was "handled"
            (help/version/error), or nullopt on success. */
        std::optional<int> runParse (CLI::App& app, const std::vector<std::string>& argv)
        {
            std::vector<const char*> cargv;
            cargv.reserve (argv.size());

            for (const auto& a : argv)
                cargv.push_back (a.c_str());

            try
            {
                app.parse ((int) cargv.size(), cargv.data());
            }
            catch (const CLI::ParseError& e)
            {
                return app.exit (e);
            }

            return std::nullopt;
        }
    }

    //==============================================================================
    juce::StringArray tokenise (const juce::String& commandLineIn)
    {
        if (commandLineIn.contains ("strictnessLevel"))
        {
            std::cout << "!!! WARNING:\n\t\"strictnessLevel\" is deprecated and will be removed in a future version.\n"
                      << "\tPlease use --strictness-level instead\n\n";
        }

        const auto commandLine = commandLineIn.replace ("strictnessLevel", "strictness-level")
                                              .replace ("-NSDocumentRevisionsDebugMode YES", "")
                                              .trim();

        juce::StringArray args;
        args.addTokens (commandLine, true);
        args.trim();

        for (auto& s : args)
            s = s.unquoted();

        return args;
    }

    void insertImplicitValidate (juce::StringArray& args)
    {
        // If only a plugin path is supplied as the last arg, add an implicit
        // --validate option for it so the rest of the CLI works.
        if (args.size() > 0)
        {
            const bool hasCommand = hasOption (args, "--validate")
                                 || args.contains ("--help") || args.contains ("-h")
                                 || args.contains ("--version")
                                 || args.contains ("--run-tests")
                                 || hasOption (args, "--config-base64");

            if (! hasCommand && isPluginArgument (args[args.size() - 1]))
                args.insert (args.size() - 1, "--validate");
        }
    }

    juce::StringArray preprocess (const juce::String& commandLine)
    {
        auto args = tokenise (commandLine);
        insertImplicitValidate (args);
        return args;
    }

    bool isCommandLine (const juce::StringArray& tokens)
    {
        if (! tokens.isEmpty())
        {
            const auto& verb = tokens.getReference (0);

            if (verb == "validate" || verb == "run-tests" || verb == "strictness-help" || verb == "test")
                return true;
        }

        return tokens.contains ("--help") || tokens.contains ("-h")
            || tokens.contains ("--version")
            || hasOption (tokens, "--validate")
            || tokens.contains ("--run-tests")
            || tokens.contains ("--strictness-help")
            || hasOption (tokens, "--config-base64");
    }

    //==============================================================================
    DispatchResult dispatch (const juce::StringArray& tokensIn)
    {
        DispatchResult result;

        // The optional [level] argument that follows the strictness-help command/flag.
        const auto levelAfter = [] (const juce::StringArray& tokens, int idx)
        {
            if (idx >= 0 && idx + 1 < tokens.size())
                if (const auto& next = tokens.getReference (idx + 1); ! next.startsWith ("-"))
                    return juce::jlimit (1, 10, next.getIntValue());

            return 5;
        };

        // 1. Explicit subcommand verbs (the new, non-deprecated syntax).
        if (! tokensIn.isEmpty())
        {
            const auto& verb = tokensIn.getReference (0);

            if (verb == "validate")
            {
                result.command = Command::validate;
                result.validateTokens = tokensIn;
                result.validateTokens.remove (0);   // the plugin path is captured by the positional CLI option
                return result;
            }

            if (verb == "run-tests")
            {
                result.command = Command::runTests;
                return result;
            }

            if (verb == "strictness-help")
            {
                result.command = Command::strictnessHelp;
                result.strictnessLevel = levelAfter (tokensIn, 0);
                return result;
            }

            if (verb == "test")
            {
                result.command = Command::test;

                // Environment variables first, so the command line wins (matching validate).
                if (const auto env = juce::SystemStats::getEnvironmentVariable ("RECORD_MISSING", {}); env.isNotEmpty())
                    result.recordMissing = env.getIntValue() != 0 || env.equalsIgnoreCase ("true");

                if (const auto env = juce::SystemStats::getEnvironmentVariable ("TIMEOUT_MS", {}); env.isNotEmpty())
                    result.timeoutMs = env.getLargeIntValue();

                result.junitXmlPath    = juce::SystemStats::getEnvironmentVariable ("JUNIT_XML", {});
                result.jsonResultsPath = juce::SystemStats::getEnvironmentVariable ("JSON_RESULTS", {});

                // The options, plus the positional acceptance-test config (the first
                // non-option token after the verb).
                // Accept "--name=value" as well as "--name value", as validate (CLI11) does
                juce::StringArray tokens;

                for (int i = 1; i < tokensIn.size(); ++i)
                {
                    const auto& token = tokensIn.getReference (i);

                    if (token.startsWith ("--record-missing="))
                    {
                        result.error = "--record-missing doesn't take a value (got \"" + token + "\")";
                        return result;
                    }

                    if (token.startsWith ("--") && token.contains ("="))
                    {
                        tokens.add (token.upToFirstOccurrenceOf ("=", false, false));
                        tokens.add (token.fromFirstOccurrenceOf ("=", false, false));
                    }
                    else
                    {
                        tokens.add (token);
                    }
                }

                for (int i = 0; i < tokens.size(); ++i)
                {
                    const auto& token = tokens.getReference (i);

                    if (token == "--record-missing")
                    {
                        result.recordMissing = true;
                    }
                    else if (token == "--timeout-ms")
                    {
                        const auto value = i + 1 < tokens.size() ? tokens.getReference (++i) : juce::String();
                        const auto digits = value.startsWith ("-") ? value.substring (1) : value;

                        if (digits.isEmpty() || ! digits.containsOnly ("0123456789"))
                        {
                            result.error = "--timeout-ms needs a whole number of milliseconds (got \"" + value + "\")";
                            break;
                        }

                        result.timeoutMs = value.getLargeIntValue();
                    }
                    else if (token == "--junit-xml" || token == "--json-results")
                    {
                        const auto value = i + 1 < tokens.size() ? tokens.getReference (++i) : juce::String();

                        if (value.isEmpty() || value.startsWith ("--"))
                        {
                            result.error = token + " needs a file path";
                            break;
                        }

                        (token == "--junit-xml" ? result.junitXmlPath : result.jsonResultsPath) = value;
                    }
                    else if (token == "--plugin")
                    {
                        const auto value = i + 1 < tokens.size() ? tokens.getReference (++i) : juce::String();

                        if (value.isEmpty() || value.startsWith ("--"))
                        {
                            result.error = "--plugin needs a plugin path or AU id";
                            break;
                        }

                        result.testPluginOverride = value;
                    }
                    else if (token.startsWith ("-"))
                    {
                        result.error = "unknown option for test: " + token;
                        break;
                    }
                    else if (result.testConfigPath.isEmpty())
                    {
                        result.testConfigPath = token;
                    }
                    else
                    {
                        result.error = "unexpected argument for test: " + token + " (only one config can be given)";
                        break;
                    }
                }

                return result;
            }
        }

        // 2. Deprecated flat command flags.
        if (tokensIn.contains ("--run-tests"))
        {
            result.command = Command::runTests;
            result.deprecatedAlias = true;
            return result;
        }

        if (tokensIn.contains ("--strictness-help"))
        {
            result.command = Command::strictnessHelp;
            result.deprecatedAlias = true;
            result.strictnessLevel = levelAfter (tokensIn, tokensIn.indexOf ("--strictness-help"));
            return result;
        }

        // 3. Default: validate. An explicit --validate flag (but not the bare-path
        //    shorthand, nor the internal --config-base64 handoff) is a deprecated alias.
        result.command = Command::validate;
        result.deprecatedAlias = hasOption (tokensIn, "--validate") && ! hasOption (tokensIn, "--config-base64");
        result.validateTokens = tokensIn;
        insertImplicitValidate (result.validateTokens);
        return result;
    }

    static bool hasUriScheme (const juce::String& s)
    {
        // RFC 3986: scheme = ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) followed by ':'.
        // A single-letter scheme is a Windows drive letter (C:\...), so needs at least two.
        const auto colon = s.indexOfChar (':');

        return colon >= 2
            && juce::CharacterFunctions::isLetter (s[0])
            && s.substring (0, colon).containsOnly ("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.");
    }

    juce::String resolvePluginPath (const juce::String& raw)
    {
        // Resolve relative/home paths against the working directory. Absolute
        // paths, URIs (e.g. LV2 plugin URIs such as urn:... or https://...) and
        // bare component IDs (no '.' or '~') are left untouched.
        if (hasUriScheme (raw))
            return raw;

        if (raw.contains ("~") || raw.contains ("."))
            return juce::File::getCurrentWorkingDirectory().getChildFile (raw).getFullPathName();

        return raw;
    }

    //==============================================================================
    ParseResult parseTokens (const juce::StringArray& tokens, const EnvProvider& env)
    {
        ParseResult result;
        auto& s = result.settings;

        // --config-base64 carries a fully-resolved settings set from the parent
        // process and is authoritative. It is for internal use only and must not be
        // combined with other options (which would otherwise be silently ignored);
        // the only companion allowed is --validate.
        if (const auto b64 = valueForOption (tokens, "--config-base64"); b64.isNotEmpty())
        {
            for (const auto& token : tokens)
            {
                if (! token.startsWith ("-") || token == "-")
                    continue; // a value, not an option

                if (const auto name = token.upToFirstOccurrenceOf ("=", false, false);
                    name != "--config-base64" && name != "--validate")
                {
                    std::cerr << "*** FAILED: --config-base64 is for internal use and cannot be combined "
                              << "with other options (got " << name << ")" << std::endl;
                    result.exitCode = 1;
                    result.handled = true;
                    return result;
                }
            }

            s = settings_serializer::fromJsonString (decodeBase64 (b64).toStdString());
            s.validatePath = resolvePluginPath (juce::String (s.validatePath)).toStdString();
            return result;
        }

        // 1. Environment layer (env-var names derived from the registered options).
        {
            CLI::App envApp;
            configureApp (envApp, s);

            if (const auto code = runParse (envApp, buildEnvArgv (envApp, env)); code)
            {
                result.exitCode = *code;
                result.handled = true;
                return result;
            }
        }

        // 2. --config layer: repeatable, inline JSON or file, merged per key in
        //    command-line order (last wins). Beats the environment, loses to CLI.
        if (const auto configs = allValuesForOption (tokens, "--config"); ! configs.isEmpty())
        {
            auto merged = settings_serializer::toJson (s);

            for (const auto& source : configs)
                merged.merge_patch (loadConfigFile (source));

            s = merged.get<PluginvalSettings>();
        }

        // 3. Command-line layer: the individual options beat everything.
        {
            CLI::App cliApp { "Validate plugins to test compatibility with hosts and verify plugin API conformance" };
            configureApp (cliApp, s);

            std::vector<std::string> argv { "pluginval" };

            // --config is handled manually above; drop it (and its value) here so
            // its greedy CLI11 vector parsing can't swallow the positional plugin
            // path. It stays registered purely so it appears in --help.
            for (int i = 0; i < tokens.size(); ++i)
            {
                const auto& t = tokens.getReference (i);

                if (t == "--config")        { ++i; continue; }  // skip the flag and its value
                if (t.startsWith ("--config=")) continue;       // skip the inline form

                argv.push_back (t.toStdString());
            }

            if (const auto code = runParse (cliApp, argv); code)
            {
                result.exitCode = *code;
                result.handled = true;
                return result;
            }
        }

        s.validatePath = resolvePluginPath (juce::String (s.validatePath)).toStdString();
        return result;
    }

    PluginvalSettings parse (const juce::String& commandLine, const EnvProvider& env)
    {
        return parseTokens (dispatch (tokenise (commandLine)).validateTokens, env).settings;
    }

    //==============================================================================
    juce::StringArray createChildProcessCommandLine (const juce::String& fileOrID, const PluginTests::Options& options)
    {
        const auto settings = PluginvalSettings::fromPluginTestOptions (options, fileOrID);
        const auto jsonString = settings_serializer::toJson (settings).dump();
        const auto b64 = juce::Base64::toBase64 (juce::String (jsonString));

        juce::StringArray args (juce::File::getSpecialLocation (juce::File::currentExecutableFile).getFullPathName());
        args.addArray ({ "validate", "--config-base64", b64, fileOrID });
        return args;
    }
} // namespace settings_parser
