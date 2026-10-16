#include "freecoder/core/diff.hpp"

#include <gtest/gtest.h>

#include <string>

namespace freecoder::core {
namespace {

TEST(Diff, IdenticalTextsProduceNoChanges) {
  const auto lines = diff_lines("a\nb\nc\n", "a\nb\nc\n");
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(diff_stats(lines).added, 0U);
  EXPECT_EQ(diff_stats(lines).removed, 0U);
  EXPECT_TRUE(unified_diff("a\nb\n", "a\nb\n", "f").empty());
}

TEST(Diff, TrailingNewlineOnlyIsNotAChange) {
  const auto stats = diff_stats(diff_lines("a\nb", "a\nb\n"));
  EXPECT_EQ(stats.added, 0U);
  EXPECT_EQ(stats.removed, 0U);
}

TEST(Diff, DetectsAddedLine) {
  const auto lines = diff_lines("a\nc\n", "a\nb\nc\n");
  const auto stats = diff_stats(lines);
  EXPECT_EQ(stats.added, 1U);
  EXPECT_EQ(stats.removed, 0U);
}

TEST(Diff, DetectsRemovedLine) {
  const auto stats = diff_stats(diff_lines("a\nb\nc\n", "a\nc\n"));
  EXPECT_EQ(stats.added, 0U);
  EXPECT_EQ(stats.removed, 1U);
}

TEST(Diff, DetectsChangedLine) {
  const auto stats = diff_stats(diff_lines("a\nb\nc\n", "a\nB\nc\n"));
  EXPECT_EQ(stats.added, 1U);
  EXPECT_EQ(stats.removed, 1U);
}

TEST(Diff, UnifiedDiffHasHeadersAndMarkers) {
  const std::string diff = unified_diff("one\ntwo\nthree\n", "one\nTWO\nthree\n", "notes.txt");
  EXPECT_NE(diff.find("--- a/notes.txt"), std::string::npos);
  EXPECT_NE(diff.find("+++ b/notes.txt"), std::string::npos);
  EXPECT_NE(diff.find("@@"), std::string::npos);
  EXPECT_NE(diff.find("-two"), std::string::npos);
  EXPECT_NE(diff.find("+TWO"), std::string::npos);
  EXPECT_NE(diff.find(" one"), std::string::npos);  // context line
}

TEST(Diff, SplitsDistantChangesIntoHunks) {
  std::string old_text;
  std::string new_text;
  for (int i = 0; i < 40; ++i) {
    old_text += "line" + std::to_string(i) + "\n";
    new_text += (i == 2 || i == 35) ? "CHANGED" + std::to_string(i) + "\n"
                                    : "line" + std::to_string(i) + "\n";
  }
  const std::string diff = unified_diff(old_text, new_text, "big.txt");
  // Two well-separated edits yield two hunk headers (count "@@ -").
  std::size_t hunks = 0;
  for (std::size_t pos = diff.find("@@ -"); pos != std::string::npos;
       pos = diff.find("@@ -", pos + 3)) {
    ++hunks;
  }
  EXPECT_EQ(hunks, 2U);
}

}  // namespace
}  // namespace freecoder::core
