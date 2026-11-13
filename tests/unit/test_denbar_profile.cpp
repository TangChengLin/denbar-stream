/**
 * @file tests/unit/test_denbar_profile.cpp
 * @brief Verify strict host profile parsing and complete media combination admission.
 */

// test includes
#include "../tests_common.h"

// standard includes
#include <string>

// lib includes
#include <nlohmann/json.hpp>

// local includes
#include <src/denbar/profile.h>
#include <src/denbar/protocol.h>

namespace {
  /**
   * @brief Create an independent candidate fixture with no claimed hardware qualification.
   * @return A schema version one profile.
   */
  nlohmann::json candidate() {
    return nlohmann::json::parse(R"({
      "schemaVersion":1,"id":"lab","revision":"r1","capture":"ddx",
      "encoder":"quicksync","adapterName":"Intel(R) UHD Graphics 730","outputId":"display-id",
      "requireHardware":true,"allowExperimental":false,
      "allowedModes":[
        {"codec":"hevc","width":1920,"height":1080,"fps":60,"maxBitrateKbps":40000,"qualification":"Experimental","qualificationId":""},
        {"codec":"hevc","width":2560,"height":1440,"fps":240,"maxBitrateKbps":100000,"qualification":"Experimental","qualificationId":""}
      ]})");
  }
}  // namespace

TEST(DenbarProfile, ParsesCandidatesWithoutPromotingQualification) {
  const auto profile = denbar::parse_profile(candidate().dump());
  ASSERT_TRUE(profile) << profile.error();
  EXPECT_EQ(profile->schema_version, 1);
  EXPECT_EQ(profile->encoder, "quicksync");
  ASSERT_EQ(profile->allowed_modes.size(), 2);
  EXPECT_EQ(profile->allowed_modes[1].fps, 240);
  EXPECT_EQ(profile->allowed_modes[1].qualification, "Experimental");
  EXPECT_FALSE(profile->allow_experimental);
}

TEST(DenbarProfile, RejectsMalformedVersionUnknownFieldsAndWrongTypes) {
  EXPECT_FALSE(denbar::parse_profile("not JSON"));
  EXPECT_FALSE(denbar::parse_profile("[]"));
  for (const auto &[field, value] : nlohmann::json::object({{"schemaVersion", 2}, {"encoder", "software"}, {"capture", "wgc"}, {"requireHardware", "true"}, {"allowExperimental", 1}, {"id", ""}, {"revision", ""}, {"adapterName", "bad\nencoder = software"}, {"unexpected", true}}).items()) {
    auto json = candidate();
    json[field] = value;
    EXPECT_FALSE(denbar::parse_profile(json.dump())) << field;
  }
  auto json = candidate();
  json.erase("encoder");
  EXPECT_FALSE(denbar::parse_profile(json.dump()));
  json = candidate();
  json.erase("allowExperimental");
  const auto defaults = denbar::parse_profile(json.dump());
  ASSERT_TRUE(defaults);
  EXPECT_FALSE(defaults->allow_experimental);
  EXPECT_FALSE(denbar::parse_profile(R"({"schemaVersion":1,"id":"first","id":"second"})"));
}

TEST(DenbarProfile, RejectsInvalidModesAndUnsubstantiatedVerifiedClaims) {
  for (const auto &[field, value] : nlohmann::json::object({{"codec", "av1"}, {"width", 0}, {"height", 1441}, {"fps", 561}, {"maxBitrateKbps", -1}, {"qualification", "Verified"}, {"extra", true}}).items()) {
    auto json = candidate();
    json["allowedModes"][0][field] = value;
    EXPECT_FALSE(denbar::parse_profile(json.dump())) << field;
  }
  auto json = candidate();
  json["allowedModes"].push_back(json["allowedModes"][0]);
  EXPECT_FALSE(denbar::parse_profile(json.dump()));
  json["allowedModes"] = nlohmann::json::array();
  EXPECT_FALSE(denbar::parse_profile(json.dump()));
}

TEST(DenbarProfile, AdmitsAndExports4KAndRejectsLargerEvenDimensions) {
  auto json = candidate();
  json["allowExperimental"] = true;
  auto &mode = json["allowedModes"][1];
  mode["width"] = 3840;
  mode["height"] = 2160;
  mode["fps"] = 300;
  const auto profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile) << profile.error();
  EXPECT_TRUE(denbar::validate_launch(*profile, 3840, 2160, 300, false));
  EXPECT_TRUE(denbar::validate_request(*profile, {"hevc", 3840, 2160, 300, 80000}));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 300, 80000}));
  const auto exported = nlohmann::json::parse(denbar::export_host_profile(*profile, "host"));
  EXPECT_EQ(exported["allowedModes"][1], mode);
  mode["width"] = 3842;
  EXPECT_FALSE(denbar::parse_profile(json.dump()));
  mode["width"] = 3840;
  mode["height"] = 2162;
  EXPECT_FALSE(denbar::parse_profile(json.dump()));
}

TEST(DenbarProfile, ParsesAdvertisesAndAdmitsExperimental1440p560WithoutExceedingItsProfile) {
  auto json = candidate();
  json["allowExperimental"] = true;
  json["allowedModes"][1]["fps"] = 560;
  const auto profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile) << profile.error();
  const auto launch = denbar::parse_launch_mode("2560x1440x560");
  ASSERT_TRUE(launch) << launch.error();
  EXPECT_EQ((*launch)[0], 2560);
  EXPECT_EQ((*launch)[1], 1440);
  EXPECT_EQ((*launch)[2], 560);
  EXPECT_TRUE(denbar::validate_launch(*profile, (*launch)[0], (*launch)[1], (*launch)[2], false));
  EXPECT_TRUE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 560, 100000}));
  const auto advertised = nlohmann::json::parse(denbar::export_host_profile(*profile, "host"));
  ASSERT_EQ(advertised["allowedModes"].size(), 2);
  EXPECT_EQ(advertised["allowedModes"][1], json["allowedModes"][1]);
  EXPECT_EQ(advertised["allowedModes"][1]["qualification"], "Experimental");
  EXPECT_EQ(advertised["allowedModes"][1]["qualificationId"], "");
  EXPECT_FALSE(denbar::validate_launch(*profile, 2560, 1440, 561, false));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 561, 100000}));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 560, 100001}));
  for (const int fps : {561, 1000}) {
    json["allowedModes"][1]["fps"] = fps;
    EXPECT_FALSE(denbar::parse_profile(json.dump())) << fps;
  }
}

TEST(DenbarProfile, RequiresExactCombinationAndEnforcesBitrateBeforeAdmission) {
  auto json = candidate();
  json["allowExperimental"] = true;
  const auto profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile);
  EXPECT_TRUE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 240, 100000}));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 1920, 1080, 240, 40000}));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 240, 100001}));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 240, 0}));
  EXPECT_FALSE(denbar::validate_request(*profile, {"h264", 2560, 1440, 240, 50000}));
}

TEST(DenbarProfile, ExperimentalIsOptInAndVerifiedRequiresEvidence) {
  auto json = candidate();
  auto profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile);
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 1920, 1080, 60, 20000}));
  json["allowedModes"][0]["qualification"] = "Verified";
  json["allowedModes"][0]["qualificationId"] = "run-host-client-fingerprint";
  profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile);
  EXPECT_TRUE(denbar::validate_request(*profile, {"hevc", 1920, 1080, 60, 20000}));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 240, 100000}));
}

TEST(DenbarProfile, ValidatesPartialLaunchWithoutAssumingCodecOrBitrate) {
  auto json = candidate();
  json["allowExperimental"] = true;
  json["allowedModes"][1]["fps"] = 300;
  auto profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile) << profile.error();
  EXPECT_TRUE(denbar::validate_launch(*profile, 2560, 1440, 300, false));
  EXPECT_TRUE(denbar::validate_launch(*profile, 0, 0, 0, false));
  EXPECT_FALSE(denbar::validate_launch(*profile, 1920, 1080, 300, false));
  EXPECT_FALSE(denbar::validate_launch(*profile, 2560, 1440, 301, false));
  EXPECT_FALSE(denbar::validate_launch(*profile, 2560, 1440, 560, false));
  EXPECT_FALSE(denbar::validate_request(*profile, {"hevc", 2560, 1440, 560, 80000}));
  EXPECT_FALSE(denbar::validate_launch(*profile, 2560, 1440, 300, true));
  EXPECT_FALSE(denbar::validate_launch(*profile, -1, 0, 0, false));
}

TEST(DenbarProfile, ExportsOnlyPublicCapabilitiesWithStableQualification) {
  auto json = candidate();
  json["allowExperimental"] = true;
  const auto profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile);
  const auto exported = nlohmann::json::parse(denbar::export_host_profile(*profile, "host-public-id"));
  EXPECT_EQ(exported["schemaVersion"], 1);
  EXPECT_EQ(exported["hostId"], "host-public-id");
  EXPECT_EQ(exported["profileRevision"], "r1");
  EXPECT_EQ(exported["allowedModes"][1]["qualification"], "Experimental");
  EXPECT_EQ(exported.size(), 4);
  EXPECT_FALSE(exported.contains("adapterName"));
  EXPECT_FALSE(exported.contains("credentials"));
}

TEST(DenbarProfile, ExportsOnlyEnabledModesThatTheServerWillAdmit) {
  auto json = candidate();
  auto profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile);
  EXPECT_TRUE(nlohmann::json::parse(denbar::export_host_profile(*profile, "host"))["allowedModes"].empty());
  json["allowedModes"][0]["qualification"] = "Verified";
  json["allowedModes"][0]["qualificationId"] = "evidence-fingerprint";
  profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile);
  auto exported = nlohmann::json::parse(denbar::export_host_profile(*profile, "host"));
  ASSERT_EQ(exported["allowedModes"].size(), 1);
  EXPECT_EQ(exported["allowedModes"][0]["qualification"], "Verified");
  json["allowExperimental"] = true;
  profile = denbar::parse_profile(json.dump());
  ASSERT_TRUE(profile);
  exported = nlohmann::json::parse(denbar::export_host_profile(*profile, "host"));
  ASSERT_EQ(exported["allowedModes"].size(), 2);
  for (const auto &mode : exported["allowedModes"]) {
    EXPECT_TRUE(denbar::validate_request(*profile, {mode["codec"], mode["width"], mode["height"], mode["fps"], mode["maxBitrateKbps"]}));
  }
}

TEST(DenbarProfile, RejectsUnboundedDocumentsAndAmbiguousNumericOrTextFields) {
  EXPECT_FALSE(denbar::parse_profile(std::string(1024 * 1024 + 1, ' ')));
  EXPECT_FALSE(denbar::parse_profile(std::string(20, '[') + "0" + std::string(20, ']')));
  for (const auto &value : nlohmann::json::array({1.0, true, "1", 9223372036854775807LL, 18446744073709551615ULL, -1})) {
    auto json = candidate();
    json["schemaVersion"] = value;
    EXPECT_FALSE(denbar::parse_profile(json.dump())) << value;
  }
  for (const auto &value : nlohmann::json::array({1, std::string(257, 'x'), std::string("bad\0id", 6), "bad\x7f"})) {
    auto json = candidate();
    json["id"] = value;
    EXPECT_FALSE(denbar::parse_profile(json.dump()));
  }
  auto text = candidate().dump();
  const auto position = text.find("\"fps\":60");
  ASSERT_NE(position, std::string::npos);
  text.replace(position, 8, "\"fps\":60,\"fps\":120");
  EXPECT_FALSE(denbar::parse_profile(text));
}

TEST(DenbarProfile, EnforcesCollectionAndModeLimitsAndRoundTripsValidatedSchemas) {
  auto json = candidate();
  for (const auto &value : nlohmann::json::array({nullptr, nlohmann::json::object(), nlohmann::json::array()})) {
    json["allowedModes"] = value;
    EXPECT_FALSE(denbar::parse_profile(json.dump()));
  }
  json = candidate();
  for (int i = 0; i < 64; ++i) {
    json["allowedModes"].push_back(json["allowedModes"][0]);
  }
  EXPECT_FALSE(denbar::parse_profile(json.dump()));
  for (const auto &[field, value] : nlohmann::json::object({{"width", 321}, {"height", 241}, {"qualification", "Guessed"}, {"codec", ""}}).items()) {
    json = candidate();
    json["allowedModes"][0][field] = value;
    EXPECT_FALSE(denbar::parse_profile(json.dump()));
  }
  const auto profile = denbar::parse_profile(candidate().dump());
  ASSERT_TRUE(profile);
  EXPECT_EQ(nlohmann::json::parse(denbar::serialize_profile(*profile)), candidate());
  auto collection = nlohmann::json {{"schemaVersion", 1}, {"activeProfileId", "lab"}, {"profiles", {candidate()}}};
  const auto profiles = denbar::parse_profiles(collection.dump());
  ASSERT_TRUE(profiles);
  EXPECT_EQ(nlohmann::json::parse(denbar::serialize_profiles(*profiles)), collection);
  EXPECT_FALSE(denbar::parse_profiles("broken"));
  collection["schemaVersion"] = 2;
  EXPECT_FALSE(denbar::parse_profiles(collection.dump()));
  collection["schemaVersion"] = 1;
  collection["extra"] = 1;
  EXPECT_FALSE(denbar::parse_profiles(collection.dump()));
  collection.erase("extra");
  collection["profiles"] = nullptr;
  EXPECT_FALSE(denbar::parse_profiles(collection.dump()));
  collection["profiles"] = nlohmann::json::array();
  EXPECT_FALSE(denbar::parse_profiles(collection.dump()));
  for (int i = 0; i < 33; ++i) {
    collection["profiles"].push_back(candidate());
  }
  EXPECT_FALSE(denbar::parse_profiles(collection.dump()));
}

TEST(DenbarProfile, RejectsDuplicateProfileIdsAndInvalidActiveReference) {
  auto json = nlohmann::json {{"schemaVersion", 1}, {"activeProfileId", "lab"}, {"profiles", {candidate()}}};
  ASSERT_TRUE(denbar::parse_profiles(json.dump()));
  json["profiles"].push_back(candidate());
  EXPECT_FALSE(denbar::parse_profiles(json.dump()));
  json["profiles"].erase(1);
  json["activeProfileId"] = "missing";
  EXPECT_FALSE(denbar::parse_profiles(json.dump()));
}
