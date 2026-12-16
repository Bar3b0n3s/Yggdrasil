#include "TestsPCH.h"
#include "Engine/Asset/ReplayData.h"

#include "Engine/Asset/CookedFormat.h"
#include "Engine/Core/Json/JsonReader.h"
#include "Engine/Core/Random.h"
#include "Engine/Scripting/ScriptCompiler.h"
#include "Support/Fuzz.h"
#include "Support/TestData.h"

#include <nlohmann/json.hpp>

#include <array>
#include <cmath>
#include <format>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Engine {

	namespace {

		ReplayDocument Document()
		{
			ReplayDocument d;
			d.Header.Scene = { UUID(19), "Assets/Scenes/Test.scene" };
			d.Header.Parameters.Set(Json{ { "level", 2 }, { "name", "snow ☃" }, { "nested", Json::array({ true, 0.25f }) } });
			d.Header.Seed = std::numeric_limits<uint64_t>::max();
			d.Header.EngineVersion = "1";
			d.Header.Config = "Debug";
			// M28 (Docs/Decisions/0043-m28-game-services.md decision 7): version 4's store, nested.
			d.Header.SaveData.Set(Json{ { "Best", 12.5f }, { "Progress", Json{ { "Realm", 2 }, { "Seen", Json::array({ "Fire", "Ice" }) } } } });
			d.FinalTick = 2;
			d.FinalStateHash = "0123456789abcdef";
			d.Events = {
				{ .Tick = 0, .Type = "Action", .Name = "Jump", .State = "Tap" },
				{ .Tick = 0, .Type = "Action", .Name = "Move", .Value = 0.25f },
				{ .Tick = 0, .Type = "Key", .State = "Down", .KeyName = "Space" },
				{ .Tick = 0, .Type = "MouseButton", .State = "Up", .ButtonName = "Left", .Position = glm::vec2(1, 2) },
				{ .Tick = 0, .Type = "MouseMove", .Position = glm::vec2(2, 3) },
				{ .Tick = 0, .Type = "MouseDelta", .Delta = glm::vec2(-1, 4) },
				{ .Tick = 0, .Type = "Scroll", .Delta = glm::vec2(0, 2) },
				{ .Tick = 0, .Type = "GamepadButton", .State = "Down", .ButtonName = "South", .Gamepad = 3 },
				{ .Tick = 1, .Type = "GamepadAxis", .Value = 0.7f, .Gamepad = 2, .AxisName = "LeftTrigger" },
				{ .Tick = 1, .Type = "Text", .Text = "hello ☃" },
				{ .Tick = 1, .Type = "Signal", .Name = "FrameTimeExceeded" }
			};
			return d;
		}

		ReplayBytecodeExpectation Predicate(uint64_t tick)
		{
			auto compiled = ScriptCompiler::Compile({ .Source = "true", .Mode = ScriptCompileMode::Expression, .ChunkName = "=replay-test", .JsonPointer = "/Expect/0/Luau" });
			REQUIRE(compiled.has_value());
			ReplayBytecodeExpectation e;
			e.Tick = tick;
			e.Script.Bytecode = std::move(compiled->Bytecode);
			e.Script.SourceMap = std::move(compiled->SourceMap);
			return e;
		}

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 3E): a divergence table of `count`
		// entities whose fingerprints all depend on `step`.
		ReplayDivergenceTable MakeDivergenceTable(uint64_t step, size_t count = 3)
		{
			ReplayDivergenceTable table;
			for (size_t part = 0; part < ReplayDivergenceWorldParts.size(); ++part)
				table.WorldParts.push_back(0xA0 + part);
			for (size_t index = 0; index < count; ++index)
				table.Entities.push_back({ .Entity = UUID(0x100 + index), .Fingerprint = step * 16 + index });
			return table;
		}

		// The blob of `table` appended to `chain`, which accepts it.
		std::vector<std::byte> AppendTable(ReplayDivergenceDeltaWriter& chain, const ReplayDivergenceTable& table)
		{
			Result<std::vector<std::byte>> blob = chain.Append(table);
			REQUIRE_MESSAGE(blob.has_value(), blob.error().ToString());
			return std::move(*blob);
		}

		// `document` (Document(), FinalTick 2) with one checkpoint at tick 1, a Game header and a divergence record in `mode`.
		ReplayDocument WithDivergence(ReplayDocument document, ReplayDivergenceMode mode)
		{
			document.Header.Game = ReplayGameVersion{ .Version = "0.3.0", .Label = "demo", .Development = true, .EngineVersion = "0.14.0" };
			document.Divergence = mode;
			document.Checkpoints = { { .Tick = 1, .StateHash = "00000000000000aa", .Divergence = std::nullopt } };
			if (mode == ReplayDivergenceMode::Sketch)
			{
				document.Checkpoints[0].Divergence = EncodeReplayDivergenceSketch(MakeDivergenceTable(1));
				document.FinalDivergence = EncodeReplayDivergenceSketch(MakeDivergenceTable(2));
			}
			else
			{
				ReplayDivergenceDeltaWriter chain;
				document.Checkpoints[0].Divergence = AppendTable(chain, MakeDivergenceTable(1));
				document.FinalDivergence = AppendTable(chain, MakeDivergenceTable(2, 4));
			}
			return document;
		}

	}

	TEST_SUITE("Asset")
	{
		TEST_CASE("ReplayData: recorded parameters in the header form read back unchanged from text and cooked replays")
		{
			// 0.123456789 and 1/3 are not floats: a recording that started from them would replay with other values.
			const Json raw = { { "ratio", 0.123456789 }, { "third", 1.0 / 3.0 }, { "level", 123456789012 }, { "nested", Json{ { "half", 0.5 } } } };
			const auto canonical = CanonicalizeReplayParameters(raw);
			REQUIRE_MESSAGE(canonical, (canonical ? "" : canonical.error().ToString()));
			const auto number = [&canonical](std::string_view name)
			{
				const auto member = JsonReader(*canonical).GetMember(name);
				REQUIRE(member);
				const auto value = member->ReadDouble();
				REQUIRE(value);
				return *value;
			};
			// Floats are stored as float (§6): each reads back as the float nearest the requested value.
			CHECK(static_cast<float>(number("ratio")) == 0.123456789f);
			CHECK(number("ratio") != 0.123456789);
			CHECK(static_cast<float>(number("third")) == 1.0f / 3.0f);
			CHECK(JsonReader(*canonical).ReadMember<uint64_t>("level").value_or(0) == 123456789012u);
			// The members keep their order; each float reads back as its shortest float text.
			CHECK(*canonical == JsonReader::Parse(R"({"ratio":0.12345679,"third":0.33333334,"level":123456789012,"nested":{"half":0.5}})").value_or(Json()));
			const auto again = CanonicalizeReplayParameters(*canonical);
			REQUIRE(again);
			CHECK(*again == *canonical);

			ReplayDocument d = Document();
			d.Header.Parameters.Set(*canonical);
			const auto text = ReplayToText(d);
			REQUIRE(text);
			ReplayLoadReport report;
			const auto loaded = ReplayFromText(*text, report, true);
			REQUIRE_MESSAGE(loaded, (loaded ? "" : loaded.error().ToString()));
			CHECK(loaded->Header.Parameters.Get() == *canonical);
			const auto cooked = CookReplay(d, {}, 1);
			REQUIRE_MESSAGE(cooked, (cooked ? "" : cooked.error().ToString()));
			const auto decoded = LoadCookedReplay(*cooked);
			REQUIRE_MESSAGE(decoded, (decoded ? "" : decoded.error().ToString()));
			CHECK((*decoded)->Header.Parameters.Get() == *canonical);

			// A value the format cannot store fails when the recording starts, located at its member.
			const auto huge = CanonicalizeReplayParameters(Json{ { "big", 1e39 } }, "/parameters");
			REQUIRE_FALSE(huge);
			CHECK(huge.error().GetCode() == ErrorCode::Validation);
			CHECK(huge.error().GetLocation().JsonPointer == std::optional<std::string>("/parameters/big"));
			const auto array = CanonicalizeReplayParameters(Json::array({ 1 }), "/parameters");
			REQUIRE_FALSE(array);
			CHECK(array.error().GetLocation().JsonPointer == std::optional<std::string>("/parameters"));
		}

		TEST_CASE("ReplayData: canonical source round trips every input event and header parameter")
		{
			const auto d = Document();
			auto text = ReplayToText(d);
			REQUIRE(text.has_value());
			ReplayLoadReport report;
			auto read = ReplayFromText(*text, report, true);
			REQUIRE(read.has_value());
			CHECK(report.FileVersion == ReplayFormatVersion);
			CHECK(report.Diagnostics.empty());
			CHECK(read->Header.Seed == d.Header.Seed);
			CHECK(read->Header.Parameters == d.Header.Parameters);
			auto roundTrip = ReplayToText(*read);
			REQUIRE(roundTrip);
			CHECK(*roundTrip == *text);
			auto cooked = CookReplay(d, {}, 4);
			REQUIRE(cooked.has_value());
			auto loaded = LoadCookedReplay(*cooked);
			REQUIRE(loaded.has_value());
			CHECK((*loaded)->Events.size() == d.Events.size());
			ReplayDocument restored = d;
			restored.Events = (*loaded)->Events;
			auto restoredText = ReplayToText(restored);
			REQUIRE(restoredText);
			CHECK(*restoredText == *text);
		}

		TEST_CASE("ReplayData: scene handles survive moves and configuration is informational")
		{
			auto d = Document();
			auto previous = d.Header.Scene.Handle;
			d.Header.Scene.Path = "Assets/Moved.scene";
			d.Header.Config = "Dist";
			auto cooked = CookReplay(d, {}, 1);
			REQUIRE(cooked.has_value());
			auto loaded = LoadCookedReplay(*cooked);
			REQUIRE(loaded.has_value());
			CHECK((*loaded)->Header.Scene.Handle == previous);
			CHECK((*loaded)->Header.Config == "Dist");
			CHECK((*loaded)->FinalStateHash == d.FinalStateHash);
		}

		TEST_CASE("ReplayData: malformed fields and newer versions return located errors")
		{
			auto json = ReplayToJson(Document());
			REQUIRE(json.has_value());
			ReplayLoadReport report;
			SUBCASE("new version")
			{
				(*json)["Version"] = ReplayFormatVersion + 1;
				auto result = ReplayFromJson(*json, report);
				REQUIRE_FALSE(result);
				CHECK(result.error().GetCode() == ErrorCode::UnsupportedVersion);
			}
			SUBCASE("finite and bounded")
			{
				(*json)["FixedHz"] = 0;
				auto result = ReplayFromJson(*json, report);
				REQUIRE_FALSE(result);
				CHECK(result.error().GetLocation().JsonPointer == "/FixedHz");
			}
			SUBCASE("inappropriate event member")
			{
				(*json)["Events"][2]["Value"] = 0;
				auto result = ReplayFromJson(*json, report);
				REQUIRE_FALSE(result);
				CHECK(result.error().GetLocation().JsonPointer == "/Events/2/Value");
			}
			SUBCASE("unknown fields")
			{
				(*json)["Future"] = true;
				CHECK(ReplayFromJson(*json, report));
				CHECK(report.Diagnostics.size() == 1);
				CHECK_FALSE(ReplayFromJson(*json, report, true));
			}
			SUBCASE("object parameters")
			{
				(*json)["Parameters"] = Json::array();
				CHECK_FALSE(ReplayFromJson(*json, report));
			}
			SUBCASE("invalid text")
			{
				auto d = Document();
				d.Events.back().Text = std::string(1, static_cast<char>(0xff));
				CHECK_FALSE(ValidateReplayDocument(d));
			}
		}

		TEST_CASE("ReplayData: event and expectation tick boundaries are validated without reordering ties")
		{
			auto d = Document();
			d.Expect = { { 0, "true" }, { 2, "true" } };
			REQUIRE(ValidateReplayDocument(d));
			auto text = ReplayToText(d);
			REQUIRE(text);
			ReplayLoadReport report;
			auto result = ReplayFromText(*text, report);
			REQUIRE(result);
			CHECK(result->Events[0].Name == "Jump");
			CHECK(result->Events[1].Name == "Move");
			d.Events.back().Tick = 2;
			CHECK_FALSE(ValidateReplayDocument(d));
			d.Events.back().Tick = 0;
			CHECK_FALSE(ValidateReplayDocument(d));
			d.Events = {};
			d.Expect.back().Tick = 3;
			CHECK_FALSE(ValidateReplayDocument(d));
			d.Expect = {};
			d.FinalTick = 0;
			CHECK(ValidateReplayDocument(d));
		}

		TEST_CASE("ReplayData: cooked expectations load without a Luau compiler")
		{
			auto d = Document();
			d.Expect = { { 1, "true" } };
			const std::array bytecode{ Predicate(1) };
			auto cooked = CookReplay(d, bytecode, 7);
			REQUIRE(cooked);
			auto loaded = LoadCookedReplay(*cooked);
			REQUIRE(loaded);
			REQUIRE((*loaded)->Expect.size() == 1);
			CHECK((*loaded)->Expect[0].Script.Bytecode == bytecode[0].Script.Bytecode);
			CHECK((*loaded)->Expect[0].Script.SourceMap.JsonPointer == "/Expect/0/Luau");
			CHECK((*loaded)->Expect[0].Script.SourceMap.GeneratedPrefixLines == 1);
		}

		TEST_CASE("ReplayData: cooked payload rejects truncation corrupt hashes and mismatched expectation counts")
		{
			auto d = Document();
			auto cooked = CookReplay(d, {}, 1);
			REQUIRE(cooked);
			for (size_t i = 0; i < cooked->size(); ++i)
				CHECK_FALSE(LoadCookedReplay(std::span<const std::byte>(*cooked).first(i)));
			auto corrupt = *cooked;
			corrupt.back() ^= std::byte{ 1 };
			CHECK_FALSE(LoadCookedReplay(corrupt));
			d.Expect = { { 0, "true" } };
			CHECK_FALSE(CookReplay(d, {}, 1));
			const std::array wrongTick{ Predicate(1) };
			CHECK_FALSE(CookReplay(d, wrongTick, 1));
			auto artifact = ReadCookedArtifact(*cooked);
			REQUIRE(artifact);
			Buffer payload(artifact->Payload.begin(), artifact->Payload.end());
			payload.push_back(std::byte{ 0 });
			CHECK_FALSE(LoadCookedReplay(WriteCookedArtifact(AssetType::Replay, ReplayData::FormatVersion, 1, payload)));
		}

		// M16 friction S2-01 (FX-4): version 2 adds the state-hash checkpoints. A version 1 file still loads, migrated with
		// none (only its final hash is compared, as before), and writes back canonically in the current version (4, with a
		// null start fingerprint, Docs/Decisions/0030-m19-contract.md decision 2, and an empty SaveData,
		// Docs/Decisions/0043-m28-game-services.md decision 7), the bytes project.upgrade then writes
		// (Tests/Data/Formats/Replay/v1.upgraded.replay).
		TEST_CASE("ReplayData: a version 1 replay migrates to the current version with no checkpoints")
		{
			const Result<std::string> v1 = Test::ReadTestDataText("Formats/Replay/v1.replay");
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v1.upgraded.replay");
			REQUIRE(v1.has_value());
			REQUIRE(upgraded.has_value());
			ReplayLoadReport report;
			const auto migrated = ReplayFromText(*v1, report, true);
			REQUIRE_MESSAGE(migrated.has_value(), migrated.error().ToString());
			CHECK(report.FileVersion == 1);
			CHECK(report.Diagnostics.empty());
			CHECK(migrated->Version == ReplayFormatVersion);
			CHECK(migrated->Checkpoints.empty());
			CHECK_FALSE(migrated->Fingerprint.has_value());
			CHECK(migrated->Header.SaveData.Get() == Json::object());
			CHECK(migrated->FinalStateHash == "3e0c91a2b4d5f607");
			const auto text = ReplayToText(*migrated);
			REQUIRE(text.has_value());
			CHECK(*text == *upgraded);
			// The written form reads back unchanged, in the current version.
			const auto again = ReplayFromText(*upgraded, report, true);
			REQUIRE(again.has_value());
			CHECK(report.FileVersion == ReplayFormatVersion);
			CHECK(ReplayToText(*again).value_or("") == *upgraded);

			// Version 1 has no Checkpoints: one there is an unknown member (a warning, an error when strict) and is ignored.
			const auto document = JsonReader::Parse(*v1);
			REQUIRE(document.has_value());
			Json withCheckpoints = *document;
			withCheckpoints["Checkpoints"] = Json::array({ Json{ { "Tick", 60 }, { "StateHash", "0123456789abcdef" } } });
			const auto lenient = ReplayFromJson(withCheckpoints, report);
			REQUIRE(lenient.has_value());
			CHECK(lenient->Checkpoints.empty());
			REQUIRE(report.Diagnostics.size() == 1);
			CHECK(report.Diagnostics[0].JsonPointer == "/Checkpoints");
			CHECK_FALSE(ReplayFromJson(withCheckpoints, report, true).has_value());
			// Later versions require them.
			Json missing = JsonReader::Parse(*upgraded).value_or(Json());
			missing.erase("Checkpoints");
			CHECK_FALSE(ReplayFromJson(missing, report).has_value());
		}

		TEST_CASE("ReplayData: checkpoints round trip through the source and cooked replays and are validated")
		{
			auto d = Document();
			d.FinalTick = 200;
			d.Checkpoints = { { .Tick = 60, .StateHash = "00000000000000ff" }, { .Tick = 120, .StateHash = "fedcba9876543210" } };
			REQUIRE(ValidateReplayDocument(d));
			const auto text = ReplayToText(d);
			REQUIRE(text.has_value());
			CHECK(text->find("\"Checkpoints\": [") < text->find("\"FinalTick\""));
			CHECK(text->find("\"Expect\": [") < text->find("\"Checkpoints\": ["));
			ReplayLoadReport report;
			const auto read = ReplayFromText(*text, report, true);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			REQUIRE(read->Checkpoints.size() == 2);
			CHECK(read->Checkpoints[1].Tick == 120);
			CHECK(read->Checkpoints[1].StateHash == "fedcba9876543210");
			const auto cooked = CookReplay(d, {}, 1);
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			const auto loaded = LoadCookedReplay(*cooked);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			REQUIRE((*loaded)->Checkpoints.size() == 2);
			CHECK((*loaded)->Checkpoints[0].Tick == 60);
			CHECK((*loaded)->Checkpoints[0].StateHash == "00000000000000ff");
			CHECK((*loaded)->Checkpoints[1].StateHash == "fedcba9876543210");
			// Every truncation of the payload is refused.
			for (size_t size = 0; size < cooked->size(); ++size)
				CHECK_FALSE(LoadCookedReplay(std::span<const std::byte>(*cooked).first(size)));
			// A cooked replay of payload version 1 (no checkpoints) is UnsupportedVersion: the cache rebuilds it.
			const auto artifact = ReadCookedArtifact(*cooked);
			REQUIRE(artifact.has_value());
			const auto older = LoadCookedReplay(WriteCookedArtifact(AssetType::Replay, 1, 1, Buffer(artifact->Payload.begin(), artifact->Payload.end())));
			REQUIRE_FALSE(older.has_value());
			CHECK(older.error().GetCode() == ErrorCode::UnsupportedVersion);

			const auto refused = [](const ReplayDocument& document, std::string_view pointer)
			{
				const Status valid = ValidateReplayDocument(document);
				REQUIRE_FALSE(valid.has_value());
				CHECK(valid.error().GetLocation().JsonPointer == std::optional<std::string>(pointer));
			};
			auto unordered = d;
			std::swap(unordered.Checkpoints[0], unordered.Checkpoints[1]);
			refused(unordered, "/Checkpoints/1/Tick");
			auto duplicate = d;
			duplicate.Checkpoints[1].Tick = 60;
			refused(duplicate, "/Checkpoints/1/Tick");
			auto setup = d;
			setup.Checkpoints[0].Tick = 0;
			refused(setup, "/Checkpoints/0/Tick");
			auto atFinal = d;
			atFinal.Checkpoints[1].Tick = d.FinalTick;
			refused(atFinal, "/Checkpoints/1/Tick");
			auto uppercase = d;
			uppercase.Checkpoints[0].StateHash = "00000000000000FF";
			refused(uppercase, "/Checkpoints/0/StateHash");
			auto shortHash = d;
			shortHash.Checkpoints[1].StateHash = "abc";
			refused(shortHash, "/Checkpoints/1/StateHash");
		}

		TEST_CASE("ReplayData: seeded source and binary mutations never assert or crash" * doctest::test_suite(Test::FuzzSuite))
		{
			// The seed corpus (Docs/Decisions/0024-m15-contract.md decision 13): the synthetic document, which holds every
			// event kind (M28's Signal included) and a nested SaveData header, and FeatureTest's committed replays (long event lists, multi-line Luau expectations), each as text
			// and cooked with its expectations compiled as ReplayImporter compiles them. Each iteration draws its seed from its
			// own Random.
			struct ReplaySeed
			{
				std::string Text;
				Buffer Cooked;
				Buffer Payload;
			};
			const auto makeSeed = [](const ReplayDocument& document)
			{
				std::vector<ReplayBytecodeExpectation> expectations;
				for (size_t index = 0; index < document.Expect.size(); ++index)
				{
					const std::string pointer = std::format("/Expect/{}/Luau", index);
					auto compiled = ScriptCompiler::Compile({ .Source = document.Expect[index].Luau, .Mode = ScriptCompileMode::ExpressionOrChunk, .ChunkName = "=replay-fuzz", .JsonPointer = pointer });
					REQUIRE_MESSAGE(compiled.has_value(), compiled.error().ToString());
					ReplayBytecodeExpectation expectation;
					expectation.Tick = document.Expect[index].Tick;
					expectation.Script.Bytecode = std::move(compiled->Bytecode);
					expectation.Script.SourceMap = std::move(compiled->SourceMap);
					expectations.push_back(std::move(expectation));
				}
				auto text = ReplayToText(document);
				auto cooked = CookReplay(document, expectations, 1);
				REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
				REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
				const auto view = ReadCookedArtifact(*cooked);
				REQUIRE(view.has_value());
				return ReplaySeed{ .Text = std::move(*text), .Cooked = *cooked, .Payload = Buffer(view->Payload.begin(), view->Payload.end()) };
			};
			std::vector<ReplaySeed> seeds;
			seeds.push_back(makeSeed(Document()));
			// A replay with a start fingerprint (Docs/Decisions/0030-m19-contract.md decision 2), so its reader and its
			// cooked codec meet mutated fingerprints too.
			ReplayDocument printed = Document();
			printed.Fingerprint = ReplayFingerprint{
				.Entities = { { .Entity = UUID(0x11), .Path = "/Camera", .Hash = "00000000000000a1", .Components = { { .Component = "Transform", .Hash = "00000000000000b1" }, { .Component = "Camera", .Hash = "00000000000000c1" } } },
					{ .Entity = UUID(0x22), .Path = "/Board", .Hash = "00000000000000a2", .Components = {} } },
				.Assets = { { .Handle = UUID(0x515), .Path = "Assets/Scripts/Board.luau", .Type = "Script", .Hash = "00000000000000d1" } },
			};
			seeds.push_back(makeSeed(printed));
			// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 5): a version 5 header's start locale, so the reader and the
			// cooked codec meet mutated locales and presence flags too.
			ReplayDocument localized = Document();
			localized.Header.Locale = "pt-BR";
			seeds.push_back(makeSeed(localized));
			// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 6): version 6's Game header and both
			// forms of the divergence record, so the reader, the base64 and the sketch and chain checks meet mutated ones too.
			for (const ReplayDivergenceMode mode : { ReplayDivergenceMode::Sketch, ReplayDivergenceMode::Exact })
				seeds.push_back(makeSeed(WithDivergence(Document(), mode)));
			// The W71.4 review's nit 13: null blobs (a checkpoint's table not taken, which an exact chain skips, so the final is
			// the chain's first table) and a null Game; and the version 1 to 5 text readers, version 6's migration paths, each
			// file as written beside the cooked form of the document it migrates to.
			ReplayDocument nulls = WithDivergence(Document(), ReplayDivergenceMode::Exact);
			nulls.Checkpoints.front().Divergence.reset();
			ReplayDivergenceDeltaWriter fresh;
			nulls.FinalDivergence = AppendTable(fresh, MakeDivergenceTable(2, 4));
			nulls.Header.Game.reset();
			seeds.push_back(makeSeed(nulls));
			for (int version = 1; version < static_cast<int>(ReplayDivergenceFormatVersion); ++version)
			{
				CAPTURE(version);
				const Result<std::string> text = Test::ReadTestDataText(std::format("Formats/Replay/v{}.replay", version));
				REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
				ReplayLoadReport report;
				const auto migrated = ReplayFromText(*text, report);
				REQUIRE_MESSAGE(migrated.has_value(), migrated.error().ToString());
				REQUIRE(report.FileVersion == static_cast<uint32_t>(version));
				ReplaySeed seed = makeSeed(*migrated);
				seed.Text = *text;
				seeds.push_back(std::move(seed));
			}
			const std::vector<std::string> featureTestReplays = Test::ReadFuzzSeedTexts(Test::GetRepositoryRoot() / "Projects/FeatureTest/Assets", ".replay");
			REQUIRE(featureTestReplays.size() >= 2);
			for (const std::string& replay : featureTestReplays)
			{
				ReplayLoadReport report;
				const auto parsed = ReplayFromText(replay, report);
				REQUIRE_MESSAGE(parsed.has_value(), parsed.error().ToString());
				REQUIRE_FALSE(parsed->Expect.empty());
				seeds.push_back(makeSeed(*parsed));
			}

			const Test::FuzzRun run = Test::RunFuzzCase(731, 1000, [&seeds](Random& random, uint64_t /*index*/)
			{
				const ReplaySeed& seed = seeds[static_cast<size_t>(random.NextU64() % seeds.size())];
				// The text form: a document the parser accepts is valid.
				std::string source = seed.Text;
				Test::MutateText(source, random);
				ReplayLoadReport report;
				const auto parsed = ReplayFromText(source, report);
				if (parsed)
					CHECK(ValidateReplayDocument(*parsed));
				// One flipped bit after the header always fails the payload hash.
				Buffer bytes = seed.Cooked;
				bytes[CookedHeader::Size + random.NextU64() % (bytes.size() - CookedHeader::Size)] ^= std::byte{ 1 };
				CHECK_FALSE(LoadCookedReplay(bytes));
				// A mutated payload sealed again reaches the cooked decoder, which validates what it decoded.
				Buffer inner = seed.Payload;
				Test::MutateBytes(inner, random);
				const auto decoded = LoadCookedReplay(WriteCookedArtifact(ReplayData::StaticType, ReplayData::FormatVersion, 1, inner));
				if (decoded)
					CHECK((*decoded)->FinalStateHash.size() == 16);
				return parsed.has_value();
			});
			if (Test::IsFuzzSample(run.Range))
				CHECK(run.Counts.Rejected > 0);
		}

		// Docs/Decisions/0030-m19-contract.md decision 2 (A-FPRINT): version 3 adds the start fingerprint after Config. A
		// version 2 file (the reserved fixture Formats/Replay/v2) migrates to the current version with a null one, nothing
		// recorded, and writes back as the bytes project.upgrade writes (Formats/Replay/v2.upgraded, version 4 since M28); in
		// version 2 a Fingerprint member is unknown, and version 3 requires it.
		// M28 (Docs/Decisions/0043-m28-game-services.md decision 7): version 4 adds the header's SaveData after Config and the
		// Signal event type. A version 3 file (Formats/Replay/v3, which v2's upgrade wrote before M28) migrates with an empty
		// SaveData and writes back as the bytes project.upgrade writes (Formats/Replay/v3.upgraded); in version 3 a SaveData
		// member is unknown and a Signal event is refused, and version 4 requires SaveData.
		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 5): the migration's target is the current version, 5, whose
		// Locale a version 3 file migrates as null (the bytes of Formats/Replay/v3.upgraded, written again at version 5).
		TEST_CASE("ReplayData: a version 3 replay migrates to the current version with an empty save-data store, and refuses what version 4 adds")
		{
			const Result<std::string> v3 = Test::ReadTestDataText("Formats/Replay/v3.replay");
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v3.upgraded.replay");
			REQUIRE(v3.has_value());
			REQUIRE(upgraded.has_value());
			ReplayLoadReport report;
			const auto migrated = ReplayFromText(*v3, report, true);
			REQUIRE_MESSAGE(migrated.has_value(), migrated.error().ToString());
			CHECK(report.FileVersion == 3);
			CHECK(report.Diagnostics.empty());
			CHECK(migrated->Version == ReplayFormatVersion);
			CHECK(migrated->Header.SaveData.Get() == Json::object());
			CHECK_FALSE(migrated->Header.Locale.has_value());
			const auto text = ReplayToText(*migrated);
			REQUIRE(text.has_value());
			CHECK(*text == *upgraded);
			const auto again = ReplayFromText(*upgraded, report, true);
			REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
			CHECK(report.FileVersion == ReplayFormatVersion);
			CHECK(ReplayToText(*again).value_or("") == *upgraded);

			// Version 3 knows neither member nor event type.
			auto withSaveData = JsonReader::Parse(*v3);
			REQUIRE(withSaveData.has_value());
			(*withSaveData)["SaveData"] = Json::object();
			CHECK_FALSE(ReplayFromJson(*withSaveData, report, true).has_value());
			auto withSignal = JsonReader::Parse(*v3);
			REQUIRE(withSignal.has_value());
			(*withSignal)["Events"].push_back(Json{ { "Tick", 400 }, { "Type", "Signal" }, { "Name", "FrameTimeExceeded" } });
			CHECK_FALSE(ReplayFromJson(*withSignal, report, true).has_value());
			// Version 4 requires SaveData, an object.
			auto withoutSaveData = JsonReader::Parse(*upgraded);
			REQUIRE(withoutSaveData.has_value());
			withoutSaveData->erase("SaveData");
			CHECK_FALSE(ReplayFromJson(*withoutSaveData, report, true).has_value());
			(*withoutSaveData)["SaveData"] = Json::array();
			CHECK_FALSE(ReplayFromJson(*withoutSaveData, report, true).has_value());
		}

		// M38 (Docs/Decisions/0055-m38-runtime-locale.md decision 5; Roadmap M38's acceptance): version 5 adds the header's
		// Locale after SaveData. A version 4 file (Formats/Replay/v4) migrates with a null one, which plays in the project's
		// locale, and writes back as the bytes project.upgrade writes (Formats/Replay/v4.upgraded); in version 4 a Locale member
		// is unknown, and version 5 requires it, a string (empty or a tag) or null.
		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decision 6): the current version is 6, so the
		// upgraded fixtures are written again at 6 (a null Game and a null Divergence), and the case reads a version 4 file as
		// the current version; renamed from "...reads as version 5 with a null locale", its checks kept.
		TEST_CASE("ReplayData: a version 4 replay reads as the current version with a null locale")
		{
			const Result<std::string> v4 = Test::ReadTestDataText("Formats/Replay/v4.replay");
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v4.upgraded.replay");
			REQUIRE(v4.has_value());
			REQUIRE(upgraded.has_value());
			CHECK(ReplayFormatVersion == 6);
			CHECK(ReplayLocaleFormatVersion == 5);
			ReplayLoadReport report;
			const auto migrated = ReplayFromText(*v4, report, true);
			REQUIRE_MESSAGE(migrated.has_value(), migrated.error().ToString());
			CHECK(report.FileVersion == 4);
			CHECK(report.Diagnostics.empty());
			CHECK(migrated->Version == 6);
			CHECK_FALSE(migrated->Header.Locale.has_value());
			const auto text = ReplayToText(*migrated);
			REQUIRE(text.has_value());
			CHECK(*text == *upgraded);
			const auto again = ReplayFromText(*upgraded, report, true);
			REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
			CHECK(report.FileVersion == 6);
			CHECK_FALSE(again->Header.Locale.has_value());
			CHECK(ReplayToText(*again).value_or("") == *upgraded);

			// Version 4 knows no Locale member.
			auto withLocale = JsonReader::Parse(*v4);
			REQUIRE(withLocale.has_value());
			(*withLocale)["Locale"] = "de";
			CHECK_FALSE(ReplayFromJson(*withLocale, report, true).has_value());
			// Version 5 and later require it: a string that is empty or a tag, or null.
			auto document = JsonReader::Parse(*upgraded);
			REQUIRE(document.has_value());
			document->erase("Locale");
			CHECK_FALSE(ReplayFromJson(*document, report, true).has_value());
			for (const Json& invalid : { Json(7), Json::array(), Json("de_DE"), Json("-de") })
			{
				CAPTURE(invalid.dump());
				(*document)["Locale"] = invalid;
				CHECK_FALSE(ReplayFromJson(*document, report, true).has_value());
			}
			for (const std::string_view valid : { "", "ar", "pt-BR" })
			{
				CAPTURE(valid);
				(*document)["Locale"] = std::string(valid);
				const auto read = ReplayFromJson(*document, report, true);
				REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
				CHECK(read->Header.Locale == std::optional<std::string>(valid));
			}
		}

		TEST_CASE("ReplayData: version 5 keeps the start locale, a null one included, through text and cooking")
		{
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v4.upgraded.replay");
			REQUIRE(upgraded.has_value());
			ReplayLoadReport report;
			auto document = ReplayFromText(*upgraded, report, true);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			document->Expect.clear();
			const std::vector<ReplayBytecodeExpectation> bytecode;
			for (const std::optional<std::string>& locale : { std::optional<std::string>(), std::optional<std::string>(""), std::optional<std::string>("ar") })
			{
				CAPTURE(locale.value_or("<null>"));
				document->Header.Locale = locale;
				const auto text = ReplayToText(*document);
				REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
				const auto read = ReplayFromText(*text, report, true);
				REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
				CHECK(read->Header.Locale == locale);
				const auto cooked = CookReplay(*read, bytecode, 1);
				REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
				const auto loaded = LoadCookedReplay(*cooked);
				REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
				CHECK((*loaded)->Header.Locale == locale);
			}
			// A malformed locale is refused by validation, so neither written nor cooked.
			document->Header.Locale = "de_DE";
			CHECK_FALSE(ReplayToText(*document).has_value());
			CHECK_FALSE(CookReplay(*document, bytecode, 1).has_value());
		}

		TEST_CASE("ReplayData: version 4 keeps the save-data store and the signals through text and cooking")
		{
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v3.upgraded.replay");
			REQUIRE(upgraded.has_value());
			ReplayLoadReport report;
			auto document = ReplayFromText(*upgraded, report, true);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			document->Header.SaveData.Set(Json{ { "Best", 12.5 }, { "Realms", Json::array({ "Fire" }) }, { "Volume", Json{ { "Music", 0.25 } } } });
			document->Events.push_back(ReplayEvent{ .Tick = 400, .Type = "Signal", .Name = "FrameTimeExceeded" });
			const auto text = ReplayToText(*document);
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			const auto read = ReplayFromText(*text, report, true);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK(read->Header.SaveData.Get() == document->Header.SaveData.Get());
			REQUIRE(read->Events.size() == document->Events.size());
			CHECK(read->Events.back().Type == "Signal");
			CHECK(read->Events.back().Name == "FrameTimeExceeded");

			const std::vector<ReplayBytecodeExpectation> bytecode;
			ReplayDocument withoutExpect = *read;
			withoutExpect.Expect.clear();
			const auto cookedPlain = CookReplay(withoutExpect, bytecode, 1);
			REQUIRE_MESSAGE(cookedPlain.has_value(), cookedPlain.error().ToString());
			const auto loaded = LoadCookedReplay(*cookedPlain);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK((*loaded)->Header.SaveData.Get() == document->Header.SaveData.Get());
			REQUIRE_FALSE((*loaded)->Events.empty());
			CHECK((*loaded)->Events.back().Type == "Signal");
			CHECK((*loaded)->Events.back().Name == "FrameTimeExceeded");

			// A signal's name holds 1 to 64 bytes.
			ReplayDocument bad = withoutExpect;
			bad.Events.back().Name.clear();
			CHECK_FALSE(ReplayToText(bad).has_value());
			bad.Events.back().Name = std::string(65, 'x');
			CHECK_FALSE(ReplayToText(bad).has_value());
		}

		// M28 (decision 7; the lead's decision on the W28.1 review's departure 1): the header's SaveData holds the save-data
		// store's doubles, which the text and the cooked replay keep exactly, while Parameters keep the authored floats.
		TEST_CASE("ReplayData: the header's SaveData keeps the store's doubles exactly through text and cooking")
		{
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v3.upgraded.replay");
			REQUIRE(upgraded.has_value());
			ReplayLoadReport report;
			auto document = ReplayFromText(*upgraded, report, true);
			REQUIRE_MESSAGE(document.has_value(), document.error().ToString());
			// The W28.2 review's findings 2 and 3: -0 keeps its sign, and magnitudes of 2^63 or more are written in a form the
			// reader accepts.
			const Json store{ { "Big", 1e300 }, { "Count", 16777217.0 }, { "Huge", 0x1p64 }, { "Low", -(0x1p63 + 2048.0) },
				{ "Nested", Json{ { "Values", Json::array({ 0.1, 2.000000001 }) } } }, { "Stamp", 1731700000.123456 }, { "Zero", -0.0 } };
			// JSON numbers compare by value, so -0 equals 0: its sign is read separately.
			const auto keepsNegativeZero = [](const Json& values)
			{
				const Result<double> zero = JsonReader(values["Zero"]).ReadDouble();
				return zero.has_value() && *zero == 0.0 && std::signbit(*zero);
			};
			document->Header.SaveData.Set(store);
			document->Header.Parameters.Set(Json{ { "Ratio", 0.1 } });

			const auto text = ReplayToText(*document);
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			CHECK(text->contains("\"Count\": 16777217,"));
			CHECK(text->contains("\"Stamp\": 1731700000.123456,"));
			CHECK(text->contains("\"Huge\": 1.8446744073709552e+19,"));
			CHECK(text->contains("\"Zero\": -0.0"));
			const auto read = ReplayFromText(*text, report, true);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			// JSON numbers compare by value: a double written as 16777217 reads back as that integer.
			CHECK(read->Header.SaveData.Get() == store);
			CHECK(keepsNegativeZero(read->Header.SaveData.Get()));
			// Load then save is byte-identical.
			CHECK(ReplayToText(*read) == *text);

			ReplayDocument withoutExpect = *read;
			withoutExpect.Expect.clear();
			const auto cooked = CookReplay(withoutExpect, std::vector<ReplayBytecodeExpectation>{}, 1);
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			const auto loaded = LoadCookedReplay(*cooked);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK((*loaded)->Header.SaveData.Get() == store);
			CHECK(keepsNegativeZero((*loaded)->Header.SaveData.Get()));

			// A store number JSON cannot hold is refused at its pointer; Parameters still take only the float range.
			ReplayDocument infinite = *read;
			infinite.Header.SaveData.Set(Json{ { "Bad", std::numeric_limits<double>::infinity() } });
			const auto refused = ReplayToText(infinite);
			REQUIRE_FALSE(refused.has_value());
			CHECK(refused.error().GetLocation().JsonPointer == "/SaveData/Bad");
			ReplayDocument parameters = *read;
			parameters.Header.Parameters.Set(Json{ { "Big", 1e300 } });
			CHECK_FALSE(ReplayToText(parameters).has_value());
		}

		TEST_CASE("ReplayData: a version 2 replay migrates to the current version with a null fingerprint")
		{
			const Result<std::string> v2 = Test::ReadTestDataText("Formats/Replay/v2.replay");
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v2.upgraded.replay");
			REQUIRE(v2.has_value());
			REQUIRE(upgraded.has_value());
			ReplayLoadReport report;
			const auto migrated = ReplayFromText(*v2, report, true);
			REQUIRE_MESSAGE(migrated.has_value(), migrated.error().ToString());
			CHECK(report.FileVersion == 2);
			CHECK(report.Diagnostics.empty());
			CHECK(ReplayFingerprintFormatVersion == 3);
			CHECK(migrated->Version == ReplayFormatVersion);
			CHECK_FALSE(migrated->Fingerprint.has_value());
			REQUIRE(migrated->Checkpoints.size() == 2);
			CHECK(migrated->FinalStateHash == "3e0c91a2b4d5f607");
			const auto text = ReplayToText(*migrated);
			REQUIRE(text.has_value());
			CHECK(*text == *upgraded);
			// The written form reads back unchanged, in the current version.
			const auto again = ReplayFromText(*upgraded, report, true);
			REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
			CHECK(report.FileVersion == ReplayFormatVersion);
			CHECK(ReplayToText(*again).value_or("") == *upgraded);

			// Version 2 has no Fingerprint: one there is an unknown member (a warning, an error when strict) and is ignored.
			const auto document = JsonReader::Parse(*v2);
			REQUIRE(document.has_value());
			Json withFingerprint = *document;
			withFingerprint["Fingerprint"] = nullptr;
			const auto lenient = ReplayFromJson(withFingerprint, report);
			REQUIRE(lenient.has_value());
			CHECK_FALSE(lenient->Fingerprint.has_value());
			REQUIRE(report.Diagnostics.size() == 1);
			CHECK(report.Diagnostics[0].JsonPointer == "/Fingerprint");
			CHECK_FALSE(ReplayFromJson(withFingerprint, report, true).has_value());
			// Version 3 requires it.
			Json missing = JsonReader::Parse(*upgraded).value_or(Json());
			missing.erase("Fingerprint");
			CHECK_FALSE(ReplayFromJson(missing, report).has_value());
		}

		// Decision 2: the fingerprint is written after Config, read back member for member, carried by the cooked replay
		// (FormatVersion 3) and validated: ids and handles valid and strictly increasing, component names unique, hashes
		// canonical.
		TEST_CASE("ReplayData: the start fingerprint round trips through the source and cooked replays and is validated")
		{
			auto d = Document();
			d.Version = ReplayFormatVersion;
			ReplayFingerprint fingerprint;
			fingerprint.Entities = {
				{ .Entity = UUID(0x11), .Path = "/Camera", .Hash = "00000000000000a1", .Components = { { .Component = "Transform", .Hash = "00000000000000b1" }, { .Component = "Camera", .Hash = "00000000000000c1" } } },
				{ .Entity = UUID(0x22), .Path = "/Board", .Hash = "00000000000000a2", .Components = { { .Component = "Transform", .Hash = "00000000000000b2" } } },
			};
			fingerprint.Assets = { { .Handle = UUID(0x515), .Path = "Assets/Scripts/Board.luau", .Type = "Script", .Hash = "00000000000000d1" } };
			d.Fingerprint = fingerprint;
			REQUIRE(ValidateReplayDocument(d));
			const auto text = ReplayToText(d);
			REQUIRE(text.has_value());
			CHECK(text->find("\"Config\"") < text->find("\"Fingerprint\": {"));
			CHECK(text->find("\"Fingerprint\": {") < text->find("\"Events\": ["));
			ReplayLoadReport report;
			const auto read = ReplayFromText(*text, report, true);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			REQUIRE(read->Fingerprint.has_value());
			CHECK(*read->Fingerprint == fingerprint);

			const auto cooked = CookReplay(d, {}, ReplayFingerprintFormatVersion);
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			const auto artifact = ReadCookedArtifact(*cooked);
			REQUIRE(artifact.has_value());
			CHECK(artifact->Header.FormatVersion == ReplayData::FormatVersion);
			const auto loaded = LoadCookedReplay(*cooked);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			REQUIRE((*loaded)->Fingerprint.has_value());
			CHECK(*(*loaded)->Fingerprint == fingerprint);
			for (size_t size = 0; size < cooked->size(); ++size)
				CHECK_FALSE(LoadCookedReplay(std::span<const std::byte>(*cooked).first(size)));

			const auto refused = [&d](const ReplayFingerprint& invalid)
			{
				ReplayDocument copy = d;
				copy.Fingerprint = invalid;
				CHECK_FALSE(ValidateReplayDocument(copy).has_value());
			};
			ReplayFingerprint unordered = fingerprint;
			std::swap(unordered.Entities[0], unordered.Entities[1]);
			refused(unordered);
			ReplayFingerprint invalidId = fingerprint;
			invalidId.Entities[0].Entity = UUID();
			refused(invalidId);
			ReplayFingerprint duplicateComponent = fingerprint;
			duplicateComponent.Entities[0].Components[1].Component = "Transform";
			refused(duplicateComponent);
			ReplayFingerprint badHash = fingerprint;
			badHash.Assets[0].Hash = "D1";
			refused(badHash);
		}

		// Decision 2: the reader takes the fingerprint strictly: an unknown member is a warning, or an error when strict, as
		// everywhere in the format; a fingerprint that is not an object or null, one missing a list, an entity whose
		// components are not an object and an asset without its type are refused, located below /Fingerprint.
		TEST_CASE("ReplayData: a malformed start fingerprint is refused at its pointer")
		{
			auto d = Document();
			d.Fingerprint = ReplayFingerprint{
				.Entities = { { .Entity = UUID(0x11), .Path = "/Camera", .Hash = "00000000000000a1", .Components = { { .Component = "Transform", .Hash = "00000000000000b1" } } } },
				.Assets = { { .Handle = UUID(0x515), .Path = "Assets/Scripts/Board.luau", .Type = "Script", .Hash = "00000000000000d1" } },
			};
			const auto valid = ReplayToJson(d);
			REQUIRE_MESSAGE(valid.has_value(), valid.error().ToString());
			ReplayLoadReport report;
			REQUIRE(ReplayFromJson(*valid, report, true).has_value());

			Json unknown = *valid;
			unknown["Fingerprint"]["Entities"][0]["Extra"] = 1;
			REQUIRE(ReplayFromJson(unknown, report).has_value());
			REQUIRE(report.Diagnostics.size() == 1);
			CHECK(report.Diagnostics[0].JsonPointer == "/Fingerprint/Entities/0/Extra");
			CHECK_FALSE(ReplayFromJson(unknown, report, true).has_value());

			const auto refusedAt = [&report](const Json& document, std::string_view pointer)
			{
				const auto read = ReplayFromJson(document, report);
				REQUIRE_FALSE(read.has_value());
				CHECK(read.error().GetCode() == ErrorCode::Validation);
				CHECK(read.error().GetLocation().JsonPointer.value_or("").starts_with(pointer));
			};
			Json scalar = *valid;
			scalar["Fingerprint"] = 3;
			refusedAt(scalar, "/Fingerprint");
			Json noAssets = *valid;
			noAssets["Fingerprint"].erase("Assets");
			refusedAt(noAssets, "/Fingerprint");
			Json listedComponents = *valid;
			listedComponents["Fingerprint"]["Entities"][0]["Components"] = Json::array({ "00000000000000b1" });
			refusedAt(listedComponents, "/Fingerprint/Entities/0/Components");
			Json untyped = *valid;
			untyped["Fingerprint"]["Assets"][0]["Type"] = "";
			refusedAt(untyped, "/Fingerprint/Assets/0/Type");
			Json uppercase = *valid;
			uppercase["Fingerprint"]["Entities"][0]["Components"]["Transform"] = "00000000000000B1";
			refusedAt(uppercase, "/Fingerprint/Entities/0/Components/Transform");
		}

		// M71 (Docs/Decisions/0095-m71-entity-fingerprints-and-game-version.md decisions 3E and 6): a version 5 file (the fixture
		// Formats/Replay/v5) migrates with a null Game and a null Divergence, holding no blob, and writes back as the bytes
		// project.upgrade writes (Formats/Replay/v5.upgraded); in version 5 the new members are unknown.
		TEST_CASE("ReplayData: a version 5 replay reads as version 6 with no divergence tables and a null Game")
		{
			const Result<std::string> v5 = Test::ReadTestDataText("Formats/Replay/v5.replay");
			const Result<std::string> upgraded = Test::ReadTestDataText("Formats/Replay/v5.upgraded.replay");
			REQUIRE(v5.has_value());
			REQUIRE(upgraded.has_value());
			CHECK(ReplayGameFormatVersion == 6);
			CHECK(ReplayDivergenceFormatVersion == 6);
			ReplayLoadReport report;
			const auto migrated = ReplayFromText(*v5, report, true);
			REQUIRE_MESSAGE(migrated.has_value(), migrated.error().ToString());
			CHECK(report.FileVersion == 5);
			CHECK(report.Diagnostics.empty());
			CHECK(migrated->Version == 6);
			CHECK_FALSE(migrated->Header.Game.has_value());
			CHECK_FALSE(migrated->Divergence.has_value());
			CHECK_FALSE(migrated->FinalDivergence.has_value());
			REQUIRE_FALSE(migrated->Checkpoints.empty());
			for (const ReplayCheckpoint& checkpoint : migrated->Checkpoints)
				CHECK_FALSE(checkpoint.Divergence.has_value());
			// Its locale and hashes are kept.
			CHECK(migrated->Header.Locale == std::optional<std::string>("de"));
			const auto text = ReplayToText(*migrated);
			REQUIRE(text.has_value());
			CHECK(*text == *upgraded);
			const auto again = ReplayFromText(*upgraded, report, true);
			REQUIRE_MESSAGE(again.has_value(), again.error().ToString());
			CHECK(report.FileVersion == 6);
			CHECK(again->FinalStateHash == migrated->FinalStateHash);
			// Version 5 knows none of version 6's members.
			for (const std::string_view member : { "Game", "Divergence", "FinalSketch", "FinalChanges" })
			{
				CAPTURE(member);
				auto document = JsonReader::Parse(*v5);
				REQUIRE(document.has_value());
				(*document)[std::string(member)] = nullptr;
				CHECK_FALSE(ReplayFromJson(*document, report, true).has_value());
			}
			// Version 6 requires Game and Divergence.
			for (const std::string_view member : { "Game", "Divergence" })
			{
				CAPTURE(member);
				auto document = JsonReader::Parse(*upgraded);
				REQUIRE(document.has_value());
				document->erase(std::string(member));
				CHECK_FALSE(ReplayFromJson(*document, report, true).has_value());
			}
		}

		TEST_CASE("ReplayData: version 6 keeps the divergence tables and the Game header through text and cooking")
		{
			const std::vector<ReplayBytecodeExpectation> bytecode = { Predicate(1) };
			for (const ReplayDivergenceMode mode : { ReplayDivergenceMode::Sketch, ReplayDivergenceMode::Exact })
			{
				CAPTURE(ReplayDivergenceModeToString(mode));
				ReplayDocument document = WithDivergence(Document(), mode);
				document.Expect = { { .Tick = 1, .Luau = "true" } };
				const auto text = ReplayToText(document);
				REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
				// The members in the format's order: Game after Locale, Divergence after Fingerprint, the final blob after
				// FinalStateHash, each checkpoint's member named by the form.
				const std::string_view checkpointMember = mode == ReplayDivergenceMode::Sketch ? "\"Sketch\"" : "\"Changes\"";
				const std::string_view finalMember = mode == ReplayDivergenceMode::Sketch ? "\"FinalSketch\"" : "\"FinalChanges\"";
				CHECK(text->find("\"Locale\"") < text->find("\"Game\""));
				CHECK(text->find("\"Game\"") < text->find("\"Fingerprint\""));
				CHECK(text->find("\"Fingerprint\"") < text->find("\"Divergence\""));
				CHECK(text->find("\"Divergence\"") < text->find("\"Events\""));
				CHECK(text->find(checkpointMember) != std::string::npos);
				CHECK(text->find("\"FinalStateHash\"") < text->find(finalMember));
				ReplayLoadReport report;
				const auto read = ReplayFromText(*text, report, true);
				REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
				CHECK(read->Header.Game == document.Header.Game);
				CHECK(read->Divergence == mode);
				CHECK(read->Checkpoints.front().Divergence == document.Checkpoints.front().Divergence);
				CHECK(read->FinalDivergence == document.FinalDivergence);
				CHECK(ReplayToText(*read).value_or("") == *text);

				const auto cooked = CookReplay(*read, bytecode, 1);
				REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
				const auto loaded = LoadCookedReplay(*cooked);
				REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
				CHECK((*loaded)->Header.Game == document.Header.Game);
				CHECK((*loaded)->Divergence == mode);
				CHECK((*loaded)->Checkpoints.front().Divergence == document.Checkpoints.front().Divergence);
				CHECK((*loaded)->FinalDivergence == document.FinalDivergence);
			}
			// A null blob (a table that could not be taken, which the chain skips) and a document without Game keep their nulls.
			ReplayDocument nulls = WithDivergence(Document(), ReplayDivergenceMode::Exact);
			nulls.Checkpoints.front().Divergence.reset();
			ReplayDivergenceDeltaWriter fresh;
			nulls.FinalDivergence = AppendTable(fresh, MakeDivergenceTable(2, 4));
			nulls.Header.Game.reset();
			const auto text = ReplayToText(nulls);
			REQUIRE_MESSAGE(text.has_value(), text.error().ToString());
			CHECK(text->contains("\"Changes\": null"));
			CHECK(text->contains("\"Game\": null"));
			ReplayLoadReport report;
			const auto read = ReplayFromText(*text, report, true);
			REQUIRE_MESSAGE(read.has_value(), read.error().ToString());
			CHECK_FALSE(read->Checkpoints.front().Divergence.has_value());
			CHECK_FALSE(read->Header.Game.has_value());
			const auto cooked = CookReplay(*read, {}, 1);
			REQUIRE_MESSAGE(cooked.has_value(), cooked.error().ToString());
			const auto loaded = LoadCookedReplay(*cooked);
			REQUIRE_MESSAGE(loaded.has_value(), loaded.error().ToString());
			CHECK_FALSE((*loaded)->Checkpoints.front().Divergence.has_value());
			CHECK((*loaded)->FinalDivergence == nulls.FinalDivergence);
		}

		TEST_CASE("ReplayData: a malformed sketch, table or Game header is refused at its pointer")
		{
			ReplayLoadReport report;
			const auto refusedAt = [&report](const Json& document, std::string_view pointer)
			{
				CAPTURE(pointer);
				const auto read = ReplayFromJson(document, report, true);
				REQUIRE_FALSE(read.has_value());
				CHECK(read.error().GetCode() == ErrorCode::Validation);
				CHECK(read.error().GetLocation().JsonPointer.value_or("") == pointer);
			};
			const auto valid = [](ReplayDivergenceMode mode)
			{
				const auto json = ReplayToJson(WithDivergence(Document(), mode));
				REQUIRE_MESSAGE(json.has_value(), json.error().ToString());
				return *json;
			};
			const Json sketch = valid(ReplayDivergenceMode::Sketch);
			const Json exact = valid(ReplayDivergenceMode::Exact);
			REQUIRE(ReplayFromJson(sketch, report, true).has_value());
			REQUIRE(ReplayFromJson(exact, report, true).has_value());

			// The sketch: base64 and its exact size.
			Json shortSketch = sketch;
			const std::vector<std::byte> bytes = EncodeReplayDivergenceSketch(MakeDivergenceTable(1));
			shortSketch["Checkpoints"][0]["Sketch"] = EncodeReplayDivergenceText(std::span<const std::byte>(bytes).first(bytes.size() - 3));
			refusedAt(shortSketch, "/Checkpoints/0/Sketch");
			Json notBase64 = sketch;
			notBase64["FinalSketch"] = "not base64!";
			refusedAt(notBase64, "/FinalSketch");
			// The members follow the form: a sketch document holds no FinalChanges, and needs its FinalSketch.
			Json wrongMember = sketch;
			wrongMember["FinalChanges"] = nullptr;
			refusedAt(wrongMember, "/FinalChanges");
			Json noFinal = sketch;
			noFinal.erase("FinalSketch");
			refusedAt(noFinal, "/FinalSketch");
			Json unknownForm = sketch;
			unknownForm["Divergence"] = "Full";
			refusedAt(unknownForm, "/Divergence");
			// A null Divergence holds no blob.
			Json blobWithoutForm = sketch;
			blobWithoutForm["Divergence"] = nullptr;
			blobWithoutForm.erase("FinalSketch");
			CHECK_FALSE(ReplayFromJson(blobWithoutForm, report, true).has_value());

			// The exact chain must read: a second blob before its first, trailing bytes, a removed index never set.
			ReplayDivergenceDeltaWriter chain;
			const std::vector<std::byte> first = AppendTable(chain, MakeDivergenceTable(1));
			const std::vector<std::byte> second = AppendTable(chain, MakeDivergenceTable(2, 4));
			Json outOfOrder = exact;
			outOfOrder["Checkpoints"][0]["Changes"] = EncodeReplayDivergenceText(second);
			outOfOrder["FinalChanges"] = EncodeReplayDivergenceText(first);
			refusedAt(outOfOrder, "/Checkpoints/0/Changes");
			Json trailing = exact;
			std::vector<std::byte> longer = second;
			longer.push_back(std::byte{ 0 });
			trailing["FinalChanges"] = EncodeReplayDivergenceText(longer);
			refusedAt(trailing, "/FinalChanges");
			std::vector<std::byte> removal(first.begin(), first.begin() + 1 + 8 * 8);
			removal.push_back(std::byte{ 0 }); // no set entry
			removal.push_back(std::byte{ 1 }); // one removed entry
			removal.push_back(std::byte{ 0 }); // index 0, which no table set
			Json removedAbsent = exact;
			removedAbsent["Checkpoints"][0]["Changes"] = EncodeReplayDivergenceText(removal);
			refusedAt(removedAbsent, "/Checkpoints/0/Changes");

			// The W71.4 review's finding 5: every refusal of the chain's reader, each blob hand-built beside a twin that differs
			// only in the refused detail and reads (so the refusal is that detail's), the first located at its checkpoint and
			// the ones that need a previous table at the final.
			const auto littleEndian = [](std::initializer_list<uint64_t> values, std::initializer_list<int> widths)
			{
				std::vector<std::byte> out;
				auto width = widths.begin();
				for (const uint64_t value : values)
				{
					for (int byte = 0; byte < *width; ++byte)
						out.push_back(static_cast<std::byte>((value >> (8 * byte)) & 0xFF));
					++width;
				}
				return out;
			};
			// A blob of `parts` zero world parts, then `body`.
			const auto exactBlob = [](std::vector<std::byte> body, size_t parts = ReplayDivergenceWorldParts.size())
			{
				std::vector<std::byte> out(1 + 8 * parts);
				out[0] = static_cast<std::byte>(parts);
				out.insert(out.end(), body.begin(), body.end());
				return out;
			};
			const auto chainOf = [&exact](const std::vector<std::byte>& checkpoint, const std::optional<std::vector<std::byte>>& final)
			{
				Json document = exact;
				document["Checkpoints"][0]["Changes"] = EncodeReplayDivergenceText(checkpoint);
				document["FinalChanges"] = final.has_value() ? Json(EncodeReplayDivergenceText(*final)) : Json(nullptr);
				return document;
			};
			const auto readsAndRefused = [&report, &refusedAt](const Json& twin, const Json& refused, std::string_view pointer)
			{
				CHECK(ReplayFromJson(twin, report, true).has_value());
				refusedAt(refused, pointer);
			};
			constexpr uint64_t IdA = 0x51;
			constexpr uint64_t IdB = 0x52;
			// One set entry (index 0, new: IdA, fingerprint 7) and no removal: a first table that reads.
			const std::vector<std::byte> one = exactBlob(littleEndian({ 1, 0, IdA, 7, 0 }, { 1, 1, 8, 8, 1 }));
			// A new id twice in one blob, and a new id the dictionary holds already.
			readsAndRefused(chainOf(exactBlob(littleEndian({ 2, 0, IdA, 7, 0, IdB, 8, 0 }, { 1, 1, 8, 8, 1, 8, 8, 1 })), std::nullopt),
				chainOf(exactBlob(littleEndian({ 2, 0, IdA, 7, 0, IdA, 8, 0 }, { 1, 1, 8, 8, 1, 8, 8, 1 })), std::nullopt), "/Checkpoints/0/Changes");
			readsAndRefused(chainOf(one, exactBlob(littleEndian({ 1, 1, IdB, 8, 0 }, { 1, 1, 8, 8, 1 }))),
				chainOf(one, exactBlob(littleEndian({ 1, 1, IdA, 8, 0 }, { 1, 1, 8, 8, 1 }))), "/FinalChanges");
			// An index both set and removed.
			readsAndRefused(chainOf(one, exactBlob(littleEndian({ 1, 0, 9, 0 }, { 1, 1, 8, 1 }))),
				chainOf(one, exactBlob(littleEndian({ 1, 0, 9, 1, 0 }, { 1, 1, 8, 1, 1 }))), "/FinalChanges");
			// A varint with a redundant high byte, and one longer than 5 bytes, each the set count 0 of an empty table.
			const Json emptyTable = chainOf(exactBlob(littleEndian({ 0, 0 }, { 1, 1 })), std::nullopt);
			readsAndRefused(emptyTable, chainOf(exactBlob(littleEndian({ 0x80, 0x00, 0 }, { 1, 1, 1 })), std::nullopt), "/Checkpoints/0/Changes");
			readsAndRefused(emptyTable, chainOf(exactBlob(littleEndian({ 0x80, 0x80, 0x80, 0x80, 0x80, 0x00, 0 }, { 1, 1, 1, 1, 1, 1, 1 })), std::nullopt), "/Checkpoints/0/Changes");
			// A set count, and a removed count, beyond the bytes left.
			readsAndRefused(emptyTable, chainOf(exactBlob(littleEndian({ 100, 0 }, { 1, 1 })), std::nullopt), "/Checkpoints/0/Changes");
			readsAndRefused(emptyTable, chainOf(exactBlob(littleEndian({ 0, 100 }, { 1, 1 })), std::nullopt), "/Checkpoints/0/Changes");
			// More than 32 world parts.
			readsAndRefused(chainOf(exactBlob(littleEndian({ 0, 0 }, { 1, 1 }), MaxReplayDivergenceWorldParts), std::nullopt),
				chainOf(exactBlob(littleEndian({ 0, 0 }, { 1, 1 }), MaxReplayDivergenceWorldParts + 1), std::nullopt), "/Checkpoints/0/Changes");

			// The Game header: its members and their rules.
			Json badVersion = sketch;
			badVersion["Game"]["Version"] = "1.0";
			refusedAt(badVersion, "/Game/Version");
			Json badLabel = sketch;
			badLabel["Game"]["Label"] = "two words";
			refusedAt(badLabel, "/Game/Label");
			Json noDevelopment = sketch;
			noDevelopment["Game"].erase("Development");
			CHECK_FALSE(ReplayFromJson(noDevelopment, report, true).has_value());
			Json extra = sketch;
			extra["Game"]["Build"] = "abc";
			refusedAt(extra, "/Game/Build");
			Json notUtf8 = sketch;
			notUtf8["Game"]["EngineVersion"] = std::string("0.14.\xff");
			refusedAt(notUtf8, "/Game/EngineVersion");

			// The cooked form is validated before it is written: a sketch blob of another size.
			ReplayDocument cookable = WithDivergence(Document(), ReplayDivergenceMode::Sketch);
			cookable.Checkpoints.front().Divergence->pop_back();
			CHECK_FALSE(CookReplay(cookable, {}, 1).has_value());
			CHECK_FALSE(ValidateReplayDocument(cookable).has_value());

			// The cooked reader (the W71.4 review's finding 5): a payload whose Game presence byte, Development byte, form byte
			// or blob length lies, sealed again, is refused as Validation; the payload as written reads. The tail after the
			// start fingerprint: the presence byte, Version, Label, Development, EngineVersion, the form byte, then each blob
			// (a u32 length and its bytes), the checkpoint's and the final's.
			const ReplayDocument cooked = WithDivergence(Document(), ReplayDivergenceMode::Sketch);
			const auto artifact = CookReplay(cooked, {}, 1);
			REQUIRE_MESSAGE(artifact.has_value(), artifact.error().ToString());
			const auto view = ReadCookedArtifact(*artifact);
			REQUIRE(view.has_value());
			const Buffer payload(view->Payload.begin(), view->Payload.end());
			const ReplayGameVersion& game = *cooked.Header.Game;
			const size_t blobs = 2 * (4 + GetReplayDivergenceSketchBytes(ReplayDivergenceWorldParts.size()));
			const size_t gameBytes = 1 + (4 + game.Version.size()) + (4 + game.Label.size()) + 1 + (4 + game.EngineVersion.size());
			REQUIRE(payload.size() > gameBytes + 1 + blobs);
			const size_t presence = payload.size() - blobs - 1 - gameBytes;
			const size_t development = presence + 1 + (4 + game.Version.size()) + (4 + game.Label.size());
			const size_t form = presence + gameBytes;
			const size_t firstBlob = form + 1;
			REQUIRE(payload[presence] == std::byte{ 1 });
			REQUIRE(payload[development] == std::byte{ 1 });
			REQUIRE(payload[form] == std::byte{ 1 });
			const auto sealed = [](const Buffer& sealedPayload)
			{
				return LoadCookedReplay(WriteCookedArtifact(ReplayData::StaticType, ReplayData::FormatVersion, 1, sealedPayload));
			};
			REQUIRE(sealed(payload).has_value());
			const auto lie = [&payload, &sealed](size_t offset, std::byte value, size_t count = 1)
			{
				Buffer mutated = payload;
				for (size_t index = 0; index < count; ++index)
					mutated[offset + index] = value;
				const auto loaded = sealed(mutated);
				REQUIRE_FALSE(loaded.has_value());
				CHECK(loaded.error().GetCode() == ErrorCode::Validation);
			};
			lie(presence, std::byte{ 2 });
			lie(development, std::byte{ 2 });
			lie(form, std::byte{ 3 });
			lie(firstBlob, std::byte{ 0xFF }, 4); // a length past the payload
		}
	}

}
