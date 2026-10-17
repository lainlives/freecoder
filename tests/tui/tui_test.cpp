#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "freecoder/tui/keys.hpp"
#include "freecoder/tui/line_editor.hpp"
#include "freecoder/tui/render.hpp"

namespace freecoder::tui {
namespace {

// --- Key decoding ------------------------------------------------------------

TEST(TuiKeys, DecodesSimpleKeys) {
  EXPECT_EQ(decode_key("a"), (Key{KeyType::Char, 'a'}));
  EXPECT_EQ(decode_key(" "), (Key{KeyType::Char, ' '}));
  EXPECT_EQ(decode_key("\r"), (Key{KeyType::Enter, 0}));
  EXPECT_EQ(decode_key("\n"), (Key{KeyType::Enter, 0}));
  EXPECT_EQ(decode_key("\x7f"), (Key{KeyType::Backspace, 0}));
  EXPECT_EQ(decode_key("\t"), (Key{KeyType::Tab, 0}));
  EXPECT_EQ(decode_key(std::string(1, '\x03')), (Key{KeyType::CtrlC, 0}));
  EXPECT_EQ(decode_key(std::string(1, '\x04')), (Key{KeyType::CtrlD, 0}));
}

TEST(TuiKeys, DecodesEscapeSequences) {
  EXPECT_EQ(decode_key("\x1b[A"), (Key{KeyType::Up, 0}));
  EXPECT_EQ(decode_key("\x1b[B"), (Key{KeyType::Down, 0}));
  EXPECT_EQ(decode_key("\x1b[C"), (Key{KeyType::Right, 0}));
  EXPECT_EQ(decode_key("\x1b[D"), (Key{KeyType::Left, 0}));
  EXPECT_EQ(decode_key("\x1b[H"), (Key{KeyType::Home, 0}));
  EXPECT_EQ(decode_key("\x1b[F"), (Key{KeyType::End, 0}));
  EXPECT_EQ(decode_key("\x1b[3~"), (Key{KeyType::Delete, 0}));
  EXPECT_EQ(decode_key("\x1b"), (Key{KeyType::Escape, 0}));
}

TEST(TuiKeys, DecodesExtendedKeys) {
  EXPECT_EQ(decode_key(std::string(1, '\x01')), (Key{KeyType::CtrlA, 0}));
  EXPECT_EQ(decode_key(std::string(1, '\x05')), (Key{KeyType::CtrlE, 0}));
  EXPECT_EQ(decode_key(std::string(1, '\x0b')), (Key{KeyType::CtrlK, 0}));
  EXPECT_EQ(decode_key(std::string(1, '\x15')), (Key{KeyType::CtrlU, 0}));
  EXPECT_EQ(decode_key(std::string(1, '\x17')), (Key{KeyType::CtrlW, 0}));
  EXPECT_EQ(decode_key("\x1b[5~"), (Key{KeyType::PageUp, 0}));
  EXPECT_EQ(decode_key("\x1b[6~"), (Key{KeyType::PageDown, 0}));
  EXPECT_EQ(decode_key("\x1b[1;5D"), (Key{KeyType::WordLeft, 0}));
  EXPECT_EQ(decode_key("\x1b"
                       "b"),
            (Key{KeyType::WordLeft, 0}));
  EXPECT_EQ(decode_key("\x1b[1;5C"), (Key{KeyType::WordRight, 0}));
  EXPECT_EQ(decode_key("\x1b"
                       "f"),
            (Key{KeyType::WordRight, 0}));
  EXPECT_EQ(decode_key("\x1b\x7f"), (Key{KeyType::CtrlW, 0}));
  EXPECT_EQ(decode_key("\x1b"
                       "d"),
            (Key{KeyType::DeleteWordForward, 0}));
}

// --- Line editor -------------------------------------------------------------

TEST(LineEditor, InsertsAndMoves) {
  LineEditor editor;
  editor.insert('a');
  editor.insert('b');
  editor.insert('c');
  EXPECT_EQ(editor.text(), "abc");
  EXPECT_EQ(editor.cursor(), 3U);

  editor.move_left();
  editor.insert('X');
  EXPECT_EQ(editor.text(), "abXc");
  EXPECT_EQ(editor.cursor(), 3U);

  editor.move_home();
  EXPECT_EQ(editor.cursor(), 0U);
  editor.delete_forward();
  EXPECT_EQ(editor.text(), "bXc");

  editor.move_end();
  editor.backspace();
  EXPECT_EQ(editor.text(), "bX");
}

TEST(LineEditor, WordMovements) {
  LineEditor editor;
  editor.set_text("hello  world  foo");
  EXPECT_EQ(editor.cursor(), 17U);

  editor.move_word_left();
  EXPECT_EQ(editor.cursor(), 14U);  // at 'f' of "foo"
  editor.move_word_left();
  EXPECT_EQ(editor.cursor(), 7U);  // at 'w' of "world"
  editor.move_word_left();
  EXPECT_EQ(editor.cursor(), 0U);  // at 'h' of "hello"
  editor.move_word_left();
  EXPECT_EQ(editor.cursor(), 0U);

  editor.move_word_right();
  EXPECT_EQ(editor.cursor(), 5U);  // past "hello"
  editor.move_word_right();
  EXPECT_EQ(editor.cursor(), 12U);  // past "world"
  editor.move_word_right();
  EXPECT_EQ(editor.cursor(), 17U);  // past "foo"
}

TEST(LineEditor, WordDeletions) {
  LineEditor editor;
  editor.set_text("hello world foo");
  editor.delete_word_back();
  EXPECT_EQ(editor.text(), "hello world ");
  EXPECT_EQ(editor.cursor(), 12U);

  editor.set_text("one two three");
  editor.move_home();
  editor.delete_word_forward();
  EXPECT_EQ(editor.text(), " two three");
  EXPECT_EQ(editor.cursor(), 0U);
}

TEST(LineEditor, LineKills) {
  LineEditor editor;
  editor.set_text("hello world");
  editor.move_home();
  editor.move_right();
  editor.move_right();  // cursor at 2 ("he|llo world")
  editor.kill_to_end();
  EXPECT_EQ(editor.text(), "he");
  EXPECT_EQ(editor.cursor(), 2U);

  editor.set_text("first second");
  editor.move_home();
  editor.move_word_right();  // cursor past "first" (5)
  editor.kill_to_start();
  EXPECT_EQ(editor.text(), " second");
  EXPECT_EQ(editor.cursor(), 0U);
}

TEST(LineEditor, HistoryRecallAndDraft) {
  LineEditor editor;
  editor.add_history("first");
  editor.add_history("second");
  editor.set_text("draft");

  editor.history_prev();
  EXPECT_EQ(editor.text(), "second");
  editor.history_prev();
  EXPECT_EQ(editor.text(), "first");
  editor.history_prev();  // no earlier entry
  EXPECT_EQ(editor.text(), "first");

  editor.history_next();
  EXPECT_EQ(editor.text(), "second");
  editor.history_next();
  EXPECT_EQ(editor.text(), "draft");  // restored the in-progress draft
}

TEST(LineEditor, HistoryDeduplicatesAdjacent) {
  LineEditor editor;
  editor.add_history("same");
  editor.add_history("same");
  editor.add_history("other");
  ASSERT_EQ(editor.history().size(), 2U);
  EXPECT_EQ(editor.history()[0], "same");
  EXPECT_EQ(editor.history()[1], "other");
}

TEST(LineEditor, AddHistoryResetsIndex) {
  LineEditor editor;
  editor.add_history("one");
  editor.add_history("two");
  editor.set_text("x");
  editor.history_prev();
  editor.add_history("three");
  editor.history_prev();
  EXPECT_EQ(editor.text(), "three");
}

// --- Rendering ---------------------------------------------------------------

TEST(TuiRender, ProducesFixedSizeFrame) {
  TuiView view;
  view.title = "freecoder";
  view.transcript = {"hello"};
  view.status = "ready";
  view.input = "abc";
  view.cursor = 3;

  const Frame frame = render_frame(view, 20, 10);
  ASSERT_EQ(frame.lines.size(), 10U);
  for (const auto& line : frame.lines) {
    EXPECT_EQ(line.size(), 20U);
  }
  EXPECT_EQ(frame.lines[0].substr(0, 9), "freecoder");
  EXPECT_EQ(frame.lines.back().substr(0, 5), "> abc");
  EXPECT_EQ(frame.cursor_row, 9);
  EXPECT_EQ(frame.cursor_col, 5);  // "> " + 3
}

TEST(TuiRender, WrapsLongLines) {
  TuiView view;
  view.title = "t";
  view.transcript = {"0123456789ab"};  // 12 chars, width 8 -> 2 lines
  const Frame frame = render_frame(view, 8, 6);
  // Row 0 is the title, rows 1..2 are the wrapped content.
  EXPECT_EQ(frame.lines[1], "01234567");
  EXPECT_EQ(frame.lines[2], "89ab    ");
}

TEST(TuiRender, ScrollsToBottom) {
  TuiView view;
  view.title = "t";
  for (int i = 0; i < 10; ++i) {
    view.transcript.push_back("line" + std::to_string(i));
  }
  const Frame frame = render_frame(view, 20, 6);  // 3 content rows
  // The last content lines before the status bar should be line7..line9.
  EXPECT_EQ(frame.lines[1].substr(0, 5), "line7");
  EXPECT_EQ(frame.lines[2].substr(0, 5), "line8");
  EXPECT_EQ(frame.lines[3].substr(0, 5), "line9");
}

TEST(TuiRender, ScrollsUpWithOffset) {
  TuiView view;
  view.title = "t";
  for (int i = 0; i < 10; ++i) {
    view.transcript.push_back("line" + std::to_string(i));
  }
  view.scroll_offset = 2;                         // Scrolled up by 2 lines
  const Frame frame = render_frame(view, 20, 6);  // 3 content rows
  // At scroll_offset = 2, content should show line5..line7 instead of line7..line9.
  EXPECT_EQ(frame.lines[1].substr(0, 5), "line5");
  EXPECT_EQ(frame.lines[2].substr(0, 5), "line6");
  EXPECT_EQ(frame.lines[3].substr(0, 5), "line7");
  // Status line should indicate scroll position.
  EXPECT_NE(frame.lines[4].find("↑ 2 lines"), std::string::npos);
}

TEST(TuiRender, ShowsStreamingText) {
  TuiView view;
  view.title = "t";
  view.streaming = "partial";
  const Frame frame = render_frame(view, 30, 6);
  EXPECT_NE(frame.lines[1].find("assistant: partial"), std::string::npos);
}

TEST(TuiRender, BusyIndicatorInTitle) {
  TuiView view;
  view.title = "t";
  view.busy = true;
  const Frame frame = render_frame(view, 20, 5);
  EXPECT_NE(frame.lines[0].find('*'), std::string::npos);
}

TEST(TuiRender, CursorColumnClampsForLongInput) {
  TuiView view;
  view.title = "t";
  view.input = "0123456789abcdef";  // 16 chars, width 8 -> avail 6
  view.cursor = 16;
  const Frame frame = render_frame(view, 8, 5);
  EXPECT_GE(frame.cursor_col, 2);
  EXPECT_LE(frame.cursor_col, 7);
}

// --- Options overlay ---------------------------------------------------------

TEST(TuiSettings, NextValueCycles) {
  Setting boolean_setting{"x", "B", "true", SettingKind::Boolean, {}, {}};
  EXPECT_EQ(next_value(boolean_setting), "false");
  boolean_setting.value = "false";
  EXPECT_EQ(next_value(boolean_setting), "true");

  Setting enum_setting{"x", "E", "b", SettingKind::Enum, {"a", "b", "c"}, {}};
  EXPECT_EQ(next_value(enum_setting), "c");
  enum_setting.value = "c";
  EXPECT_EQ(next_value(enum_setting), "a");

  Setting text_setting{"x", "T", "keep", SettingKind::Text, {}, {}};
  EXPECT_EQ(next_value(text_setting), "keep");
}

TEST(TuiSettings, PrevValueCycles) {
  Setting boolean_setting{"x", "B", "true", SettingKind::Boolean, {}, {}};
  EXPECT_EQ(prev_value(boolean_setting), "false");
  boolean_setting.value = "false";
  EXPECT_EQ(prev_value(boolean_setting), "true");

  Setting enum_setting{"x", "E", "b", SettingKind::Enum, {"a", "b", "c"}, {}};
  EXPECT_EQ(prev_value(enum_setting), "a");
  enum_setting.value = "a";
  EXPECT_EQ(prev_value(enum_setting), "c");

  Setting text_setting{"x", "T", "keep", SettingKind::Text, {}, {}};
  EXPECT_EQ(prev_value(text_setting), "keep");
}

TEST(TuiRender, OptionsOverlayListsSettings) {
  TuiView view;
  view.title = "t";
  view.options_open = true;
  view.settings = {
      Setting{"model.temperature", "Temperature", "0.7", SettingKind::Decimal, {}, "set temp"}};
  view.selected = 0;
  const Frame frame = render_frame(view, 40, 6);
  EXPECT_NE(frame.lines[0].find("[Options]"), std::string::npos);
  EXPECT_NE(frame.lines[1].find("Temperature"), std::string::npos);
  EXPECT_NE(frame.lines[1].find("0.7"), std::string::npos);
  // The status bar shows the selected setting's help.
  EXPECT_NE(frame.lines[4].find("set temp"), std::string::npos);
}

TEST(TuiRender, OptionsOverlayMasksSecrets) {
  TuiView view;
  view.title = "t";
  view.options_open = true;
  view.settings = {
      Setting{"model.api_key", "API key", "sk-secret", SettingKind::Text, {}, "token", true}};

  const Frame frame = render_frame(view, 40, 5);
  EXPECT_EQ(frame.lines[1].find("sk-secret"), std::string::npos);
  EXPECT_NE(frame.lines[1].find("****"), std::string::npos);
}

TEST(TuiRender, PickerListsModelsAndHighlights) {
  TuiView view;
  view.title = "t";
  view.picker_open = true;
  view.picker_items = {"m1", "m2"};
  view.picker_selected = 1;
  view.picker_title = "Model - openai";

  const Frame frame = render_frame(view, 40, 6);
  EXPECT_NE(frame.lines[0].find("[Models]"), std::string::npos);
  EXPECT_NE(frame.lines[1].find("m1"), std::string::npos);
  EXPECT_NE(frame.lines[2].find("> m2"), std::string::npos);
  EXPECT_NE(frame.lines[4].find("Model - openai"), std::string::npos);
}

TEST(TuiRender, PickerSupportsFiltering) {
  TuiView view;
  view.title = "t";
  view.picker_open = true;
  view.picker_items = {"gpt-4o-mini"};
  view.picker_selected = 0;
  view.picker_title = "Model - openai";
  view.picker_filter = "mini";

  const Frame frame = render_frame(view, 40, 6);
  EXPECT_NE(frame.lines[4].find("[filter: mini]"), std::string::npos);
  EXPECT_NE(frame.lines[1].find("> gpt-4o-mini"), std::string::npos);
}

TEST(TuiRender, DiffLinesAreStyled) {
  const std::string diff = "--- a/f\n+++ b/f\n@@ -1 +1 @@\n-old\n+new\n context\n";
  const auto lines = render_diff(diff);
  ASSERT_GE(lines.size(), 6U);
  EXPECT_EQ(lines[0].style, LineStyle::Header);   // --- a/f
  EXPECT_EQ(lines[2].style, LineStyle::Header);   // @@
  EXPECT_EQ(lines[3].style, LineStyle::Removed);  // -old
  EXPECT_EQ(lines[4].style, LineStyle::Added);    // +new
  EXPECT_EQ(lines[5].style, LineStyle::Plain);    // context
}

TEST(TuiRender, FrameCarriesStylesForTranscript) {
  TuiView view;
  view.title = "t";
  view.transcript = {StyledLine{"+added", LineStyle::Added},
                     StyledLine{"-removed", LineStyle::Removed}};

  const Frame frame = render_frame(view, 20, 6);
  EXPECT_EQ(frame.styles[0], LineStyle::Header);  // title
  EXPECT_EQ(frame.styles[1], LineStyle::Added);
  EXPECT_EQ(frame.styles[2], LineStyle::Removed);
  EXPECT_EQ(frame.styles.size(), frame.lines.size());
}

}  // namespace
}  // namespace freecoder::tui