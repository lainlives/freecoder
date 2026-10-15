#include "freecoder/plugin/manifest.hpp"

#include <gtest/gtest.h>

#include <string>

namespace freecoder::plugin {
namespace {

TEST(Semver, ParsesComponents) {
  auto version = parse_semver("1.2.3");
  ASSERT_TRUE(version.has_value()) << version.error().message();
  EXPECT_EQ(version->major, 1);
  EXPECT_EQ(version->minor, 2);
  EXPECT_EQ(version->patch, 3);
  EXPECT_EQ(version->to_string(), "1.2.3");
}

TEST(Semver, ToleratesPrefixAndMissingParts) {
  EXPECT_EQ(parse_semver("v2").value(), (Semver{2, 0, 0}));
  EXPECT_EQ(parse_semver("1.4").value(), (Semver{1, 4, 0}));
  EXPECT_EQ(parse_semver("1.2.3-rc1").value(), (Semver{1, 2, 3}));
  EXPECT_EQ(parse_semver("1.2.3+build.7").value(), (Semver{1, 2, 3}));
}

TEST(Semver, RejectsGarbage) {
  EXPECT_FALSE(parse_semver("").has_value());
  EXPECT_FALSE(parse_semver("x.y.z").has_value());
  EXPECT_FALSE(parse_semver("1.2.3.4").has_value());
}

TEST(VersionConstraint, EmptyMatchesEverything) {
  ASSERT_TRUE(satisfies("1.2.3", "").value());
}

TEST(VersionConstraint, Comparators) {
  EXPECT_TRUE(satisfies("1.2.3", ">=1.0.0").value());
  EXPECT_FALSE(satisfies("0.9.0", ">=1.0.0").value());
  EXPECT_TRUE(satisfies("1.2.3", "<=1.2.3").value());
  EXPECT_TRUE(satisfies("1.0.0", ">0.9.0").value());
  EXPECT_FALSE(satisfies("1.0.0", "<1.0.0").value());
  EXPECT_TRUE(satisfies("1.0.0", "=1.0.0").value());
  EXPECT_TRUE(satisfies("1.0.0", "1.0.0").value());
}

TEST(VersionConstraint, CaretAndTilde) {
  EXPECT_TRUE(satisfies("1.9.0", "^1.2.3").value());
  EXPECT_FALSE(satisfies("2.0.0", "^1.2.3").value());
  EXPECT_TRUE(satisfies("0.2.9", "^0.2.3").value());
  EXPECT_FALSE(satisfies("0.3.0", "^0.2.3").value());
  EXPECT_TRUE(satisfies("1.2.9", "~1.2.3").value());
  EXPECT_FALSE(satisfies("1.3.0", "~1.2.3").value());
}

TEST(VersionConstraint, Ranges) {
  EXPECT_TRUE(satisfies("1.5.0", ">=1.0.0, <2.0.0").value());
  EXPECT_FALSE(satisfies("2.0.0", ">=1.0.0, <2.0.0").value());
}

TEST(VersionConstraint, ReportsInvalidConstraint) {
  auto result = satisfies("1.0.0", ">=not-a-version");
  ASSERT_FALSE(result.has_value());
  EXPECT_EQ(result.error().code(), core::ErrorCode::InvalidArgument);
}

TEST(Manifest, ParsesFullDocument) {
  constexpr std::string_view text = R"({
    "id": "dev.freecoder.filetools",
    "name": "File Tools",
    "version": "0.1.0",
    "author": "freecoder",
    "description": "Filesystem tools.",
    "library": "filetools.so",
    "capabilities": ["fs", "exec"],
    "dependencies": [
      {"id": "dev.freecoder.base", "version": ">=0.1.0"},
      "dev.freecoder.util"
    ]
  })";

  auto manifest = parse_manifest(text);
  ASSERT_TRUE(manifest.has_value()) << manifest.error().message();
  EXPECT_EQ(manifest->id, "dev.freecoder.filetools");
  EXPECT_EQ(manifest->version, "0.1.0");
  EXPECT_EQ(manifest->library, "filetools.so");
  EXPECT_EQ(manifest->capabilities.size(), 2U);
  ASSERT_EQ(manifest->dependencies.size(), 2U);
  EXPECT_EQ(manifest->dependencies[0].id, "dev.freecoder.base");
  EXPECT_EQ(manifest->dependencies[0].version_constraint, ">=0.1.0");
  EXPECT_EQ(manifest->dependencies[1].id, "dev.freecoder.util");
  EXPECT_TRUE(manifest->dependencies[1].version_constraint.empty());
}

TEST(Manifest, DerivesLibraryNameFromSource) {
  auto manifest =
      parse_manifest(R"({"id": "dev.freecoder.demo"})", "/plugins/demo.freecoder.plugin");
  ASSERT_TRUE(manifest.has_value()) << manifest.error().message();
  EXPECT_EQ(manifest->library, std::string("demo") + std::string(plugin_library_extension()));
  EXPECT_EQ(manifest->library_path(),
            std::filesystem::path("/plugins") /
                (std::string("demo") + std::string(plugin_library_extension())));
}

TEST(Manifest, RequiresId) {
  auto manifest = parse_manifest(R"({"name": "no id"})");
  ASSERT_FALSE(manifest.has_value());
  EXPECT_EQ(manifest.error().code(), core::ErrorCode::InvalidArgument);
}

TEST(Manifest, RejectsInvalidJson) {
  auto manifest = parse_manifest("{not json");
  ASSERT_FALSE(manifest.has_value());
  EXPECT_EQ(manifest.error().code(), core::ErrorCode::InvalidArgument);
}

TEST(Manifest, RejectsInvalidVersion) {
  auto manifest = parse_manifest(R"({"id": "x", "version": "abc"})");
  ASSERT_FALSE(manifest.has_value());
  EXPECT_EQ(manifest.error().code(), core::ErrorCode::InvalidArgument);
}

}  // namespace
}  // namespace freecoder::plugin
