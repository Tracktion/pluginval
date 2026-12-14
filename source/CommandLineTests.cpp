/*==============================================================================

  Copyright 2018 by Tracktion Corporation.
  For more information visit www.tracktion.com

   You may also use this code under the terms of the GPL v3 (see
   www.gnu.org/licenses).

   pluginval IS PROVIDED "AS IS" WITHOUT ANY WARRANTY, AND ALL WARRANTIES, WHETHER
   EXPRESSED OR IMPLIED, INCLUDING MERCHANTABILITY AND FITNESS FOR PURPOSE, ARE
   DISCLAIMED.

 ==============================================================================*/

#include <limits>
#include <map>

struct CommandLineTests : public juce::UnitTest
{
    CommandLineTests()
        : juce::UnitTest ("CommandLineTests", "pluginval")
    {
    }

    static settings_parser::EnvProvider emptyEnv()
    {
        return [] (const juce::String&) { return juce::String(); };
    }

    static settings_parser::EnvProvider envFrom (std::map<juce::String, juce::String> vars)
    {
        return [vars = std::move (vars)] (const juce::String& name)
        {
            const auto it = vars.find (name);
            return it != vars.end() ? it->second : juce::String();
        };
    }

    static PluginvalSettings parse (const juce::String& cmd, settings_parser::EnvProvider env)
    {
        return settings_parser::parse (cmd, env);
    }

    static PluginvalSettings parse (const juce::String& cmd)
    {
        return settings_parser::parse (cmd, emptyEnv());
    }

    void runTest() override
    {
        beginTest ("Command line defaults");
        {
            const auto opts = parse ("").toPluginTestOptions();
            expectEquals (opts.strictnessLevel, 5);
            expectEquals (opts.randomSeed, (juce::int64) 0);
            expectEquals (opts.timeoutMs, (juce::int64) 30000);
            expectEquals (opts.numRepeats, 1);
            expect (opts.verbose == false);
            expect (opts.randomiseTestOrder == false);
            expect (opts.withGUI == true);
            expect (opts.realtimeCheck == RealtimeCheck::disabled);
            expect (opts.dataFile == juce::File());
            expect (opts.outputDir == juce::File());
            expect (opts.junitXmlFile == juce::File());
            expect (opts.jsonResultsFile == juce::File());
            expect (opts.sampleRates == PluginvalSettings::defaultSampleRates());
            expect (opts.blockSizes == PluginvalSettings::defaultBlockSizes());
        }

        beginTest ("Command line parser");
        {
            const auto settings = parse ("--strictness-level 7 --random-seed 1234 --timeout-ms 20000 --repeat 11 "
                                         "--data-file /path/to/file --output-dir /path/to/dir --validate /path/to/plugin");
            const auto opts = settings.toPluginTestOptions();
            expectEquals (opts.strictnessLevel, 7);
            expectEquals (opts.randomSeed, (juce::int64) 1234);
            expectEquals (opts.timeoutMs, (juce::int64) 20000);
            expectEquals (opts.numRepeats, 11);
            // Compare the raw parsed strings: juce::File would normalise these to the
            // current drive on Windows (e.g. "D:\path\to\file").
            expectEquals (juce::String (settings.dataFile), juce::String ("/path/to/file"));
            expectEquals (juce::String (settings.outputDir), juce::String ("/path/to/dir"));
            expectEquals (juce::String (settings.validatePath), juce::String ("/path/to/plugin"));
        }

        beginTest ("Negative timeout");
        {
            expectEquals ((juce::int64) parse ("--timeout-ms -1 --validate x").timeoutMs, (juce::int64) -1);
        }

        beginTest ("Command line random (hex and int)");
        {
            expectEquals ((juce::int64) parse ("--random-seed 0x7f2da1 --validate x").randomSeed, (juce::int64) 8334753);
            expectEquals ((juce::int64) parse ("--random-seed 0x692bc1f --validate x").randomSeed, (juce::int64) 110279711);
            expectEquals ((juce::int64) parse ("--random-seed 1234 --validate x").randomSeed, (juce::int64) 1234);
        }

        beginTest ("Comma-separated lists");
        {
            const auto opts = parse ("--sample-rates 22050,44100 --block-sizes 32,64,128 --validate x").toPluginTestOptions();
            expect (opts.sampleRates == std::vector<double> ({ 22050.0, 44100.0 }));
            expect (opts.blockSizes == std::vector<int> ({ 32, 64, 128 }));
        }

        beginTest ("rtcheck enum parsing");
        {
            expect (parse ("--rtcheck relaxed --validate x").realtimeCheck == RealtimeCheck::relaxed);
            expect (parse ("--rtcheck enabled --validate x").realtimeCheck == RealtimeCheck::enabled);
            expect (parse ("--validate x").realtimeCheck == RealtimeCheck::disabled);
        }

        beginTest ("Handles an absolute path to the plugin");
        {
            const auto homeDir = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName();
            expectEquals (juce::String (parse ("--validate " + homeDir + "/path/to/MyPlugin").validatePath),
                          homeDir + "/path/to/MyPlugin");
        }

        beginTest ("Handles a quoted absolute path to the plugin");
        {
            const auto homeDir = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName();
            const auto pathToQuote = homeDir + "/path/to/MyPlugin";
            expectEquals (juce::String (parse ("--validate " + pathToQuote.quoted()).validatePath),
                          homeDir + "/path/to/MyPlugin");
        }

        beginTest ("Handles a relative path");
        {
            const auto currentDir = juce::File::getCurrentWorkingDirectory();
            expectEquals (juce::String (parse ("--validate MyPlugin.vst3").validatePath),
                          currentDir.getChildFile ("MyPlugin.vst3").getFullPathName());
        }

        beginTest ("Handles a quoted relative path with spaces to the plugin");
        {
            const auto currentDir = juce::File::getCurrentWorkingDirectory();
            expectEquals (juce::String (parse (R"(--validate "My Plugin.vst3")").validatePath),
                          currentDir.getChildFile ("My Plugin.vst3").getFullPathName());
        }

       #if !JUCE_WINDOWS
        beginTest ("Handles a relative path with ./ to the plugin");
        {
            const auto currentDir = juce::File::getCurrentWorkingDirectory().getFullPathName();
            expectEquals (juce::String (parse ("--validate ./path/to/MyPlugin").validatePath),
                          currentDir + "/path/to/MyPlugin");
        }

        beginTest ("Handles a home directory relative path to the plugin");
        {
            expectEquals (juce::String (parse ("--validate ~/path/to/MyPlugin").validatePath),
                          juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName() + "/path/to/MyPlugin");
        }

        beginTest ("Handles quoted strings, spaces, and home directory relative path to the plugin");
        {
            const auto cmd = R"(--data-file "~/path/to/My File" --output-dir "~/path/to/My Directory" --validate "~/path/to/My Plugin")";
            expectEquals (juce::String (parse (cmd).validatePath),
                          juce::File::getSpecialLocation (juce::File::userHomeDirectory).getFullPathName() + "/path/to/My Plugin");
        }
       #endif

        beginTest ("Implicit validate with a relative path");
        {
            const auto currentDir = juce::File::getCurrentWorkingDirectory();
            expectEquals (juce::String (parse ("MyPlugin.vst3").validatePath),
                          currentDir.getChildFile ("MyPlugin.vst3").getFullPathName());
        }

        beginTest ("Doesn't alter component IDs");
        {
            expectEquals (juce::String (parse ("--validate MyPluginID").validatePath), juce::String ("MyPluginID"));
        }

        beginTest ("Doesn't alter plugin URIs");
        {
            expectEquals (juce::String (parse ("--validate urn:yup.audio.Prism").validatePath), juce::String ("urn:yup.audio.Prism"));
            expectEquals (juce::String (parse ("--validate https://example.com/plugins/eg-amp.lv2").validatePath),
                          juce::String ("https://example.com/plugins/eg-amp.lv2"));
        }

        beginTest ("Allows for other options after explicit --validate");
        {
            const auto currentDir = juce::File::getCurrentWorkingDirectory();
            const auto settings = parse ("--validate MyPlugin.vst3 --randomise");
            expectEquals (juce::String (settings.validatePath), currentDir.getChildFile ("MyPlugin.vst3").getFullPathName());
            expect (settings.randomiseTestOrder);
        }

        beginTest ("Should perform command line");
        {
            juce::TemporaryFile temp ("path_to_file.vst3");
            expect (temp.getFile().create());
            expect (shouldPerformCommandLine (temp.getFile().getFullPathName()));
            expect (shouldPerformCommandLine ("--run-tests"));
            expect (shouldPerformCommandLine ("--version"));
            expect (! shouldPerformCommandLine (""));
        }

        beginTest ("Environment variables");
        {
            const auto env = envFrom ({
                { "STRICTNESS_LEVEL", "7" },
                { "RANDOM_SEED", "1234" },
                { "TIMEOUT_MS", "20000" },
                { "VERBOSE", "1" },
                { "REPEAT", "11" },
                { "RANDOMISE", "1" },
                { "SKIP_GUI_TESTS", "1" },
                { "DATA_FILE", "/path/to/file" },
                { "OUTPUT_DIR", "/path/to/dir" },
                { "SAMPLE_RATES", "22050,44100" },
                { "BLOCK_SIZES", "32,64" },
                { "RTCHECK", "relaxed" },
            });

            const auto settings = parse ("--validate x", env);
            const auto opts = settings.toPluginTestOptions();
            expectEquals (opts.strictnessLevel, 7);
            expectEquals (opts.randomSeed, (juce::int64) 1234);
            expectEquals (opts.timeoutMs, (juce::int64) 20000);
            expect (opts.verbose);
            expectEquals (opts.numRepeats, 11);
            expect (opts.randomiseTestOrder);
            expect (opts.withGUI == false);
            expectEquals (juce::String (settings.dataFile), juce::String ("/path/to/file"));
            expect (opts.sampleRates == std::vector<double> ({ 22050.0, 44100.0 }));
            expect (opts.blockSizes == std::vector<int> ({ 32, 64 }));
            expect (opts.realtimeCheck == RealtimeCheck::relaxed);
        }

        beginTest ("Command line overrides environment variables");
        {
            const auto env = envFrom ({ { "STRICTNESS_LEVEL", "3" } });
            expectEquals (parse ("--validate x", env).strictnessLevel, 3);                       // env only
            expectEquals (parse ("--strictness-level 9 --validate x", env).strictnessLevel, 9);  // CLI wins
        }

        beginTest ("Precedence: CLI > --config > env > defaults");
        {
            juce::TemporaryFile configFile (".json");
            configFile.getFile().replaceWithText (R"({ "strictnessLevel": 2, "timeoutMs": 12345 })");
            const auto cfg = "--config " + configFile.getFile().getFullPathName().quoted();

            const auto env6 = envFrom ({ { "STRICTNESS_LEVEL", "6" } });

            // env beats defaults
            expectEquals (parse ("--validate x", env6).strictnessLevel, 6);

            // config alone
            {
                const auto s = parse (cfg + " --validate x");
                expectEquals (s.strictnessLevel, 2);
                expectEquals ((juce::int64) s.timeoutMs, (juce::int64) 12345);
            }

            // config beats env
            {
                const auto s = parse (cfg + " --validate x", env6);
                expectEquals (s.strictnessLevel, 2);                 // config wins over env
                expectEquals ((juce::int64) s.timeoutMs, (juce::int64) 12345);
            }

            // CLI beats config and env
            {
                const auto s = parse (cfg + " --strictness-level 9 --validate x", env6);
                expectEquals (s.strictnessLevel, 9);
                expectEquals ((juce::int64) s.timeoutMs, (juce::int64) 12345);
            }
        }

        beginTest ("Report options (--junit-xml, --json-results)");
        {
            const auto cwd = juce::File::getCurrentWorkingDirectory();

            // Command line: relative paths resolve against the working directory.
            {
                const auto settings = parse ("--junit-xml out/report.xml --json-results out/report.json --validate x");
                expectEquals (juce::String (settings.junitXml), juce::String ("out/report.xml"));
                expectEquals (juce::String (settings.jsonResults), juce::String ("out/report.json"));

                const auto opts = settings.toPluginTestOptions();
                expect (opts.junitXmlFile == cwd.getChildFile ("out/report.xml"));
                expect (opts.jsonResultsFile == cwd.getChildFile ("out/report.json"));
            }

            // Environment variables (names derived from the options).
            {
                const auto settings = parse ("--validate x", envFrom ({ { "JUNIT_XML", "env.xml" }, { "JSON_RESULTS", "env.json" } }));
                expectEquals (juce::String (settings.junitXml), juce::String ("env.xml"));
                expectEquals (juce::String (settings.jsonResults), juce::String ("env.json"));
            }

            // --config keys mirror the field names.
            {
                juce::TemporaryFile configFile (".json");
                configFile.getFile().replaceWithText (R"({ "junitXml": "cfg.xml", "jsonResults": "cfg.json" })");

                const auto settings = parse ("--config " + configFile.getFile().getFullPathName().quoted() + " --validate x");
                expectEquals (juce::String (settings.junitXml), juce::String ("cfg.xml"));
                expectEquals (juce::String (settings.jsonResults), juce::String ("cfg.json"));
            }
        }

        beginTest ("Repeatable --config merges per key, last wins");
        {
            juce::TemporaryFile baseFile (".json");
            baseFile.getFile().replaceWithText (R"({ "strictnessLevel": 2, "timeoutMs": 11111 })");

            juce::TemporaryFile overrideFile (".json");
            overrideFile.getFile().replaceWithText (R"({ "strictnessLevel": 8 })");

            const auto cmd = "--config " + baseFile.getFile().getFullPathName().quoted()
                           + " --config " + overrideFile.getFile().getFullPathName().quoted()
                           + " --validate x";

            const auto s = parse (cmd);
            expectEquals (s.strictnessLevel, 8);                       // overridden by the second file
            expectEquals ((juce::int64) s.timeoutMs, (juce::int64) 11111); // untouched, kept from the first
        }

        beginTest ("Child-process command line round-trip");
        {
            PluginTests::Options opts;
            opts.strictnessLevel    = 8;
            opts.randomSeed         = 8334753;
            opts.timeoutMs          = 15000;
            opts.verbose            = true;
            opts.numRepeats         = 3;
            opts.randomiseTestOrder = true;
            opts.withGUI            = false;
            opts.outputFilename     = "log.txt";
            opts.junitXmlFile       = juce::File::getCurrentWorkingDirectory().getChildFile ("report.xml");
            opts.jsonResultsFile    = juce::File::getCurrentWorkingDirectory().getChildFile ("report.json");
            opts.disabledTests      = juce::StringArray ({ "Test A", "Test B" });
            opts.sampleRates        = { 44100.0, 96000.0 };
            opts.blockSizes         = { 64, 512 };
            opts.realtimeCheck      = RealtimeCheck::relaxed;

            const juce::String fileOrID = "/some/dir/MyPlugin.vst3";

            const auto args = createCommandLine (fileOrID, opts);

            juce::StringArray childArgs (args);
            childArgs.remove (0); // drop the executable path
            const auto childCommandLine = childArgs.joinIntoString (" ");

            const auto [fileOrID2, opts2] = parseCommandLine (childCommandLine);

            auto expected = PluginvalSettings::fromPluginTestOptions (opts, fileOrID);
            expected.validatePath = settings_parser::resolvePluginPath (fileOrID).toStdString();

            expect (PluginvalSettings::fromPluginTestOptions (opts2, fileOrID2) == expected);
        }

        beginTest ("--config-base64 rejects extra options");
        {
            PluginTests::Options opts;
            opts.strictnessLevel = 7;

            juce::StringArray childArgs (createCommandLine ("/some/MyPlugin.vst3", opts));
            childArgs.remove (0); // drop the executable path

            // The legitimate parent -> child handoff parses fine.
            {
                const auto r = settings_parser::parseTokens (childArgs, emptyEnv());
                expect (! r.handled);
                expectEquals (r.settings.strictnessLevel, 7);
            }

            // Combining it with any other option is rejected.
            {
                childArgs.addArray ({ "--strictness-level", "9" });
                const auto r = settings_parser::parseTokens (childArgs, emptyEnv());
                expect (r.handled);
                expectEquals (r.exitCode, 1);
            }
        }

        beginTest ("Subcommand: validate with a positional plugin path");
        {
            const auto currentDir = juce::File::getCurrentWorkingDirectory();

            // Plugin path as a positional after the verb.
            expectEquals (juce::String (parse ("validate MyPlugin.vst3").validatePath),
                          currentDir.getChildFile ("MyPlugin.vst3").getFullPathName());

            // Options before the positional plugin path.
            const auto s = parse ("validate --strictness-level 8 MyPlugin.vst3");
            expectEquals (s.strictnessLevel, 8);
            expectEquals (juce::String (s.validatePath), currentDir.getChildFile ("MyPlugin.vst3").getFullPathName());

            // A bare AU component id positional is left untouched.
            expectEquals (juce::String (parse ("validate MyPluginID").validatePath), juce::String ("MyPluginID"));
        }

        beginTest ("Subcommand: validate with --config before the positional plugin");
        {
            juce::TemporaryFile configFile (".json");
            configFile.getFile().replaceWithText (R"({ "strictnessLevel": 2 })");

            const auto currentDir = juce::File::getCurrentWorkingDirectory();
            const auto cmd = "validate --config " + configFile.getFile().getFullPathName().quoted() + " MyPlugin.vst3";

            const auto s = parse (cmd);
            expectEquals (s.strictnessLevel, 2);   // --config didn't swallow the plugin path
            expectEquals (juce::String (s.validatePath), currentDir.getChildFile ("MyPlugin.vst3").getFullPathName());
        }

        beginTest ("Subcommand dispatch routing (new verbs do not warn)");
        {
            using settings_parser::Command;

            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("run-tests"));
                expect (d.command == Command::runTests);
                expect (! d.deprecatedAlias);
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("strictness-help 7"));
                expect (d.command == Command::strictnessHelp);
                expectEquals (d.strictnessLevel, 7);
                expect (! d.deprecatedAlias);
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("strictness-help"));
                expect (d.command == Command::strictnessHelp);
                expectEquals (d.strictnessLevel, 5);   // default level
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("validate MyPlugin.vst3"));
                expect (d.command == Command::validate);
                expect (! d.deprecatedAlias);
            }
        }

        beginTest ("Deprecated flat flags still route, flagged as deprecated");
        {
            using settings_parser::Command;

            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("--run-tests"));
                expect (d.command == Command::runTests);
                expect (d.deprecatedAlias);
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("--strictness-help 9"));
                expect (d.command == Command::strictnessHelp);
                expectEquals (d.strictnessLevel, 9);
                expect (d.deprecatedAlias);
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("--validate x"));
                expect (d.command == Command::validate);
                expect (d.deprecatedAlias);
            }
        }

        beginTest ("Bare-path shorthand and child handoff do not warn");
        {
            juce::TemporaryFile temp ("path_to_file.vst3");
            expect (temp.getFile().create());

            // Bare plugin path -> validate, no deprecation warning.
            const auto bare = settings_parser::dispatch (settings_parser::tokenise (temp.getFile().getFullPathName()));
            expect (bare.command == settings_parser::Command::validate);
            expect (! bare.deprecatedAlias);

            // The internal child handoff uses the explicit verb -> no warning.
            PluginTests::Options opts;
            juce::StringArray childArgs (createCommandLine ("/some/MyPlugin.vst3", opts));
            childArgs.remove (0); // drop the executable path
            const auto child = settings_parser::dispatch (childArgs);
            expect (child.command == settings_parser::Command::validate);
            expect (! child.deprecatedAlias);
        }

        beginTest ("Should perform command line recognises subcommands");
        {
            expect (shouldPerformCommandLine ("run-tests"));
            expect (shouldPerformCommandLine ("strictness-help"));
            expect (shouldPerformCommandLine ("validate MyPlugin.vst3"));
            expect (shouldPerformCommandLine ("validate MyPluginID"));
            expect (shouldPerformCommandLine ("test config.json"));
        }

        beginTest ("Subcommand: test captures the positional config path");
        {
            using settings_parser::Command;

            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json"));
                expect (d.command == Command::test);
                expect (! d.deprecatedAlias);
                expectEquals (d.testConfigPath, juce::String ("config.json"));
            }
            {
                // The config path is the first non-option token after the verb.
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test ./refs/sine.json"));
                expect (d.command == Command::test);
                expectEquals (d.testConfigPath, juce::String ("./refs/sine.json"));
            }
            {
                // Missing positional -> empty path (the runner reports the usage error).
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test"));
                expect (d.command == Command::test);
                expect (d.testConfigPath.isEmpty());
            }
        }

        beginTest ("Subcommand: test options (--record-missing, --timeout-ms)");
        {
            using settings_parser::Command;

            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --record-missing --timeout-ms 500 config.json"));
                expect (d.command == Command::test);
                expect (d.recordMissing);
                expectEquals (d.timeoutMs, (juce::int64) 500);
                expectEquals (d.testConfigPath, juce::String ("config.json"));
            }
            {
                // Options after the positional; the timeout value isn't taken as the config.
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --timeout-ms -1"));
                expectEquals (d.testConfigPath, juce::String ("config.json"));
                expectEquals (d.timeoutMs, (juce::int64) -1);
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --timeout-ms 500 config.json"));
                expectEquals (d.testConfigPath, juce::String ("config.json"));
                expect (d.error.isEmpty());
            }
            {
                // Unknown options are errors, not silently skipped (their value
                // would otherwise be taken as the config path).
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --output-dir out config.json"));
                expect (d.error.contains ("--output-dir"));
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --timeout-ms abc"));
                expect (d.error.contains ("--timeout-ms"));
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --timeout-ms"));
                expect (d.error.contains ("--timeout-ms"));
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test a.json b.json"));
                expect (d.error.contains ("b.json"));
            }
        }

        beginTest ("Subcommand: test plugin override (--plugin)");
        {
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --plugin build/P.vst3 config.json"));
                expect (d.error.isEmpty());
                expectEquals (d.testPluginOverride, juce::String ("build/P.vst3"));
                expectEquals (d.testConfigPath, juce::String ("config.json"));
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json"));
                expect (d.testPluginOverride.isEmpty());
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --plugin"));
                expect (d.error.contains ("--plugin"));
            }
            {
                // The following option isn't taken as the plugin.
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --plugin --record-missing"));
                expect (d.error.contains ("--plugin"));
            }
        }

        beginTest ("Subcommand: test report options (--junit-xml, --json-results)");
        {
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --junit-xml out/r.xml config.json --json-results out/r.json"));
                expect (d.error.isEmpty());
                expectEquals (d.junitXmlPath, juce::String ("out/r.xml"));
                expectEquals (d.jsonResultsPath, juce::String ("out/r.json"));
                expectEquals (d.testConfigPath, juce::String ("config.json"));
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --junit-xml"));
                expect (d.error.contains ("--junit-xml"));
            }
            {
                // The following option isn't taken as the file path.
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --json-results --record-missing"));
                expect (d.error.contains ("--json-results"));
            }
        }

        beginTest ("Subcommand: test options in --name=value form");
        {
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --timeout-ms=500 --junit-xml=out/r.xml --json-results=out/r.json --plugin=build/P.vst3 config.json"));
                expect (d.error.isEmpty());
                expectEquals (d.timeoutMs, (juce::int64) 500);
                expectEquals (d.junitXmlPath, juce::String ("out/r.xml"));
                expectEquals (d.jsonResultsPath, juce::String ("out/r.json"));
                expectEquals (d.testPluginOverride, juce::String ("build/P.vst3"));
                expectEquals (d.testConfigPath, juce::String ("config.json"));
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test config.json --plugin="));
                expect (d.error.contains ("--plugin"));
            }
            {
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --output-dir=out config.json"));
                expect (d.error.contains ("--output-dir"));
            }
            {
                // A flag doesn't take a value, so the value isn't taken as the config path
                const auto d = settings_parser::dispatch (settings_parser::tokenise ("test --record-missing=1 config.json"));
                expect (d.error.contains ("--record-missing"));
            }
        }

        beginTest ("Report writer: JUnit XML");
        {
            report_writer::Report report;
            report.command = "validate";
            report.target = "MyPlugin";
            report.properties.push_back ({ "strictness_level", "5" });

            report_writer::TestCase passed;
            passed.name = "Open plugin (cold)";
            passed.durationSeconds = 0.25;

            report_writer::TestCase failed;
            failed.name = "Plugin state";
            failed.status = report_writer::TestCase::Outcome::failed;
            failed.messages.add ("Expected <1 & \"2\">");
            failed.messages.add ("second message");
            failed.durationSeconds = 1.0;

            report_writer::TestCase errored;
            errored.name = "Editor";
            errored.status = report_writer::TestCase::Outcome::error;
            errored.messages.add ("couldn't run");

            report.cases = { passed, failed, errored };

            const auto xml = juce::parseXML (report_writer::toJUnitXml (report));
            expect (xml != nullptr, "the report must be well-formed XML");

            if (xml != nullptr)
            {
                expect (xml->hasTagName ("testsuites"));
                expectEquals (xml->getIntAttribute ("tests"), 3);
                expectEquals (xml->getIntAttribute ("failures"), 1);
                expectEquals (xml->getIntAttribute ("errors"), 1);
                expectEquals (xml->getStringAttribute ("time"), juce::String ("1.250"));

                const auto suite = xml->getChildByName ("testsuite");
                expect (suite != nullptr);

                if (suite != nullptr)
                {
                    expectEquals (suite->getStringAttribute ("name"), juce::String ("pluginval validate: MyPlugin"));
                    expectEquals (suite->getIntAttribute ("tests"), 3);
                    expectEquals (suite->getNumChildElements(), 4); // properties + 3 testcases

                    const auto property = suite->getChildByName ("properties")->getChildByName ("property");
                    expectEquals (property->getStringAttribute ("name"), juce::String ("strictness_level"));
                    expectEquals (property->getStringAttribute ("value"), juce::String ("5"));

                    const auto case0 = suite->getChildElement (1);
                    expectEquals (case0->getStringAttribute ("classname"), juce::String ("pluginval.validate"));
                    expectEquals (case0->getStringAttribute ("name"), juce::String ("Open plugin (cold)"));
                    expectEquals (case0->getStringAttribute ("time"), juce::String ("0.250"));
                    expectEquals (case0->getNumChildElements(), 0);

                    // Special characters survive the round trip (i.e. were escaped).
                    const auto failure = suite->getChildElement (2)->getChildByName ("failure");
                    expect (failure != nullptr);

                    if (failure != nullptr)
                    {
                        expectEquals (failure->getStringAttribute ("message"), juce::String ("Expected <1 & \"2\">"));
                        expectEquals (failure->getAllSubText(), juce::String ("Expected <1 & \"2\">\nsecond message"));
                    }

                    expect (suite->getChildElement (3)->getChildByName ("error") != nullptr);
                    expect (suite->getChildElement (3)->getChildByName ("failure") == nullptr);
                }
            }
        }

        beginTest ("Report writer: JSON");
        {
            report_writer::Report report;
            report.command = "test";
            report.target = "sine-440";
            report.properties.push_back ({ "reference", "/refs/sine-440.wav" });

            report_writer::TestCase passed;
            passed.name = "a";
            passed.durationSeconds = 0.5;

            report_writer::TestCase failed;
            failed.name = "b";
            failed.status = report_writer::TestCase::Outcome::failed;
            failed.messages.add ("[sample] too different");
            failed.details = { { "outcome", "failed" } };

            report.cases = { passed, failed };

            const auto j = report_writer::toJson (report);
            expectEquals (juce::String (j["command"].get<std::string>()), juce::String ("test"));
            expectEquals (juce::String (j["target"].get<std::string>()), juce::String ("sine-440"));
            expectEquals (juce::String (j["properties"]["reference"].get<std::string>()), juce::String ("/refs/sine-440.wav"));
            expectEquals (j["duration_ms"].get<int>(), 500);
            expectEquals (j["summary"]["tests"].get<int>(), 2);
            expectEquals (j["summary"]["passed"].get<int>(), 1);
            expectEquals (j["summary"]["failed"].get<int>(), 1);
            expectEquals (j["summary"]["errors"].get<int>(), 0);
            expectEquals ((int) j["tests"].size(), 2);
            expectEquals (juce::String (j["tests"][0]["status"].get<std::string>()), juce::String ("passed"));
            expect (! j["tests"][0].contains ("details"));
            expectEquals (juce::String (j["tests"][1]["status"].get<std::string>()), juce::String ("failed"));
            expectEquals (juce::String (j["tests"][1]["messages"][0].get<std::string>()), juce::String ("[sample] too different"));
            expectEquals (juce::String (j["tests"][1]["details"]["outcome"].get<std::string>()), juce::String ("failed"));
        }

        beginTest ("Report writer: incomplete report and file output");
        {
            const auto report = report_writer::makeIncomplete ("validate", "MyPlugin", "did not complete");
            const auto j = report_writer::toJson (report);
            expectEquals (j["summary"]["tests"].get<int>(), 1);
            expectEquals (j["summary"]["errors"].get<int>(), 1);
            expectEquals (juce::String (j["tests"][0]["messages"][0].get<std::string>()), juce::String ("did not complete"));

            // Files are written (creating parent directories); unset files are skipped.
            const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory)
                                 .getChildFile ("pluginval_report_test_" + juce::String::toHexString (juce::Random::getSystemRandom().nextInt()));
            const auto xmlFile = dir.getChildFile ("nested/report.xml");
            const auto jsonFile = dir.getChildFile ("nested/report.json");

            expect (report_writer::write (report, {}, {}));
            expect (! dir.exists());

            expect (report_writer::write (report, xmlFile, jsonFile));
            expect (juce::parseXML (xmlFile) != nullptr);
            expectEquals (nlohmann::json::parse (jsonFile.loadFileAsString().toStdString())["summary"]["errors"].get<int>(), 1);

            dir.deleteRecursively();
        }

        beginTest ("Acceptance result to report");
        {
            acceptance::TestResult result;
            result.name = "sine-440";
            result.outcome = acceptance::TestResult::Outcome::failed;
            result.durationSeconds = 2.0;

            acceptance::ComparisonResult comparison;
            comparison.passed = false;
            comparison.summary = "max abs diff 0.5";
            result.comparisons.push_back ({ "sample", comparison });

            const auto failed = acceptance::reporter::toReport (result);
            expectEquals (failed.command, juce::String ("test"));
            expectEquals ((int) failed.cases.size(), 1);
            expect (failed.cases[0].status == report_writer::TestCase::Outcome::failed);
            expectEquals (failed.cases[0].messages[0], juce::String ("[sample] max abs diff 0.5"));
            expectEquals (failed.cases[0].durationSeconds, 2.0);
            expectEquals (juce::String (failed.cases[0].details["outcome"].get<std::string>()), juce::String ("failed"));

            const auto error = acceptance::reporter::toReport (acceptance::TestResult::makeError ("t", "no plugin"));
            expect (error.cases[0].status == report_writer::TestCase::Outcome::error);
            expectEquals (error.cases[0].messages[0], juce::String ("no plugin"));

            result.outcome = acceptance::TestResult::Outcome::referenceCreated;
            result.comparisons.clear();
            expect (acceptance::reporter::toReport (result).cases[0].status == report_writer::TestCase::Outcome::passed);
        }

        beginTest ("Acceptance TestConfig JSON parsing (snake_case keys, defaults)");
        {
            const auto json = R"({
                "name": "myReverb-default",
                "plugin": "/path/to/Plugin.vst3",
                "input": { "audio": "in.wav" },
                "state": { "parameters": { "Mix": 0.5, "3": 1.0 } },
                "sample_rate": 48000,
                "block_size": 256,
                "render_duration": 2.0
            })";

            const auto config = nlohmann::ordered_json::parse (json).get<acceptance::TestConfig>();

            expectEquals (config.getName(), juce::String ("myReverb-default"));
            expectEquals (juce::String (config.plugin), juce::String ("/path/to/Plugin.vst3"));
            expectEquals (juce::String (config.inputAudio), juce::String ("in.wav"));
            expect (config.inputMidi.empty());
            expectEquals (config.sampleRate, 48000.0);
            expectEquals (config.blockSize, 256);
            expect (config.renderDuration.has_value());
            expectEquals (*config.renderDuration, 2.0);
            // state.parameters keeps file order ("Mix" sorts after "3").
            expectEquals ((int) config.stateParameters.size(), 2);
            expectEquals (juce::String (config.stateParameters[0].first), juce::String ("Mix"));
            expectEquals (config.stateParameters[0].second, 0.5);
            expectEquals (juce::String (config.stateParameters[1].first), juce::String ("3"));
            expectEquals (config.stateParameters[1].second, 1.0);

            // Omitted comparison falls back to one 16-bit LSB.
            const auto comparison = config.getComparison();
            expect (comparison.contains ("sample"));
            expectEquals (comparison["sample"].get<double>(), 1.0 / 32768.0);
        }

        beginTest ("Acceptance TestConfig preset files");
        {
            const auto vst3 = nlohmann::ordered_json::parse (R"({ "name": "t", "plugin": "P.vst3", "state": { "vstpreset": "presets/a.vstpreset" } })")
                                .get<acceptance::TestConfig>();
            expectEquals (juce::String (vst3.stateVstPreset), juce::String ("presets/a.vstpreset"));
            expect (vst3.stateFile.empty() && vst3.stateAuPreset.empty());

            const auto au = nlohmann::ordered_json::parse (R"({ "name": "t", "plugin": "P.component", "state": { "aupreset": "a.aupreset" } })")
                              .get<acceptance::TestConfig>();
            expectEquals (juce::String (au.stateAuPreset), juce::String ("a.aupreset"));

            // Round-trips through to_json (which also feeds the reference's config hash)
            nlohmann::ordered_json j;
            to_json (j, au);
            expectEquals (juce::String (j["state"]["aupreset"].get<std::string>()), juce::String ("a.aupreset"));
            expect (! j["state"].contains ("file") && ! j["state"].contains ("vstpreset"));
        }

        beginTest ("Acceptance TestConfig omitted render_duration and explicit comparison");
        {
            const auto json = R"({
                "name": "t",
                "plugin": "Plugin.vst3",
                "comparison": { "sample": 0.0 }
            })";

            const auto config = nlohmann::ordered_json::parse (json).get<acceptance::TestConfig>();
            expect (! config.renderDuration.has_value());
            expectEquals (config.getComparison()["sample"].get<double>(), 0.0);
        }

        beginTest ("Acceptance TestConfig playhead (object time signature)");
        {
            // Absent playhead -> unset (no transport supplied to the plugin).
            {
                const auto config = nlohmann::ordered_json::parse (R"({ "name": "t", "plugin": "P.vst3" })").get<acceptance::TestConfig>();
                expect (! config.playhead.has_value());
            }

            // Present playhead -> parsed, with time_signature as an object.
            {
                const auto json = R"({
                    "name": "t",
                    "plugin": "P.vst3",
                    "playhead": {
                        "bpm": 90,
                        "time_signature": { "numerator": 6, "denominator": 8 },
                        "start_ppq": 4.0
                    }
                })";

                const auto config = nlohmann::ordered_json::parse (json).get<acceptance::TestConfig>();
                expect (config.playhead.has_value());
                expectEquals (config.playhead->bpm, 90.0);
                expectEquals (config.playhead->timeSigNumerator, 6);
                expectEquals (config.playhead->timeSigDenominator, 8);
                expectEquals (config.playhead->startPpq, 4.0);
            }

            // Time signature defaults to 4/4 when omitted.
            {
                const auto config = nlohmann::ordered_json::parse (R"({ "name": "t", "plugin": "P.vst3", "playhead": { "bpm": 100 } })")
                                        .get<acceptance::TestConfig>();
                expect (config.playhead.has_value());
                expectEquals (config.playhead->timeSigNumerator, 4);
                expectEquals (config.playhead->timeSigDenominator, 4);
            }

            // An invalid (zero) denominator is rejected.
            {
                bool threw = false;
                try
                {
                    nlohmann::ordered_json::parse (R"({ "name": "t", "plugin": "P.vst3", "playhead": { "bpm": 120, "time_signature": { "numerator": 4, "denominator": 0 } } })")
                        .get<acceptance::TestConfig>();
                }
                catch (const std::exception&) { threw = true; }
                expect (threw, "expected a zero denominator to be rejected");
            }
        }

        beginTest ("Acceptance TestConfig validation");
        {
            const auto rejects = [] (const char* json)
            {
                try
                {
                    nlohmann::ordered_json::parse (json).get<acceptance::TestConfig>();
                }
                catch (const std::exception&)
                {
                    return true;
                }

                return false;
            };

            expect (! rejects (R"({ "name": "t", "plugin": "P.vst3" })"));
            expect (! rejects (R"({ "reference": "r.wav", "plugin": "P.vst3" })"), "reference alone names the test");

            expect (! rejects (R"({ "name": "t" })"), "plugin can come from --plugin instead");
            expect (rejects (R"({ "plugin": "P.vst3" })"), "name or reference is required");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "comparison": {} })"), "empty comparison");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "comparison": 1 })"), "non-object comparison");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "sample_rate": 0 })"), "zero sample_rate");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "sample_rate": -48000 })"), "negative sample_rate");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "block_size": 0 })"), "zero block_size");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "block_size": 65537 })"), "huge block_size");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "render_duration": 0 })"), "zero render_duration");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "render_duration": "1" })"), "string render_duration");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "render_duration": 1e6, "sample_rate": 48000 })"),
                    "render_duration * sample_rate overflowing int");
            expect (! rejects (R"({ "name": "t", "plugin": "P.vst3", "state": { "vstpreset": "p.vstpreset", "parameters": { "Mix": 0.5 } } })"),
                    "a preset file with parameter overrides");
            expect (rejects (R"({ "name": "t", "plugin": "P.vst3", "state": { "file": "p.state", "vstpreset": "p.vstpreset" } })"),
                    "more than one state file");
            expect (rejects (R"({ "name": "t", "plugin": "P.component", "state": { "vstpreset": "p.vstpreset", "aupreset": "p.aupreset" } })"),
                    "more than one preset file");
        }

        beginTest ("Acceptance sample comparator fails on NaN");
        {
            auto comparator = acceptance::createComparator ("sample");
            expect (comparator != nullptr);

            juce::AudioBuffer<float> reference (1, 4), output (1, 4);
            reference.clear();
            output.clear();

            expect (comparator->compare (reference, output, nlohmann::ordered_json (0.0)).passed);

            output.setSample (0, 2, std::numeric_limits<float>::quiet_NaN());
            const auto r = comparator->compare (reference, output, nlohmann::ordered_json (1.0));
            expect (! r.passed, "NaN must not pass, whatever the tolerance");
            expectEquals (r.details["first_fail_channel"].get<int>(), 0);
            expectEquals (r.details["first_fail_sample"].get<int>(), 2);
        }
    }
};

static CommandLineTests commandLineTests;
