add_executable(ReadAloudTextTest
  ReadAloudTextTest.cpp
  ${REPO_ROOT}/lib/ReadAloudText/ReadAloudText.cpp
)
target_include_directories(ReadAloudTextTest PRIVATE ${REPO_ROOT}/lib/ReadAloudText)
target_link_libraries(ReadAloudTextTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(ReadAloudTextTest)

# The page word collector, on hand-built word lists and on pages from the real chapter parser.
# Sources and include paths follow test/chapter_html_slim_parser.
set(PARSER_TEST_DIR ${REPO_ROOT}/test/chapter_html_slim_parser)
add_executable(ReadAloudPageWordsTest
  ReadAloudPageWordsTest.cpp
  ${REPO_ROOT}/src/activities/reader/ReadAloudPageWords.cpp
  ${REPO_ROOT}/lib/ReadAloudText/ReadAloudText.cpp
  ${PARSER_TEST_DIR}/ParserLinkStubs.cpp
  ${REPO_ROOT}/lib/Epub/Epub/Page.cpp
  ${REPO_ROOT}/lib/Epub/Epub/blocks/TextBlock.cpp
  ${REPO_ROOT}/lib/Epub/Epub/CjkBreaks.cpp
  ${REPO_ROOT}/lib/MiniBidi/BidiUtils.cpp
  ${REPO_ROOT}/lib/MiniBidi/minibidi.c
  ${REPO_ROOT}/lib/Epub/Epub/parsers/ChapterHtmlSlimParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/css/CssParser.cpp
  ${REPO_ROOT}/lib/Epub/Epub/ParsedText.cpp
  ${REPO_ROOT}/lib/Epub/Epub/WordStore.cpp
  ${REPO_ROOT}/lib/Epub/Epub/converters/ImageDimsProbe.cpp
  ${REPO_ROOT}/lib/Epub/Epub/converters/ImageToFramebufferDecoder.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)
target_compile_definitions(ReadAloudPageWordsTest PRIVATE CROSSPOINT_TTS=1)
target_sources(ReadAloudPageWordsTest PRIVATE
  ${REPO_ROOT}/lib/MediaOverlay/SpanIndexer.cpp
  ${REPO_ROOT}/lib/Epub/Epub/htmlEntities.cpp
)
# The parity test needs the real entity table, which the parser stubs replace.
target_compile_definitions(ReadAloudPageWordsTest PRIVATE PARSER_TEST_REAL_ENTITIES=1)
target_include_directories(ReadAloudPageWordsTest PRIVATE
  ${PARSER_TEST_DIR}/stubs
  ${REPO_ROOT}/src
  ${REPO_ROOT}/lib
  ${REPO_ROOT}/lib/ReadAloudText
  ${REPO_ROOT}/lib/Epub
  ${REPO_ROOT}/lib/Epub/Epub
  ${REPO_ROOT}/lib/Epub/Epub/parsers
  ${REPO_ROOT}/lib/Epub/Epub/css
  ${REPO_ROOT}/lib/AsciiText
  ${REPO_ROOT}/lib/EpdFont
  ${REPO_ROOT}/lib/Utf8
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/Serialization
  ${REPO_ROOT}/lib/MiniBidi
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/lib/XmlParserUtils
)
target_include_directories(ReadAloudPageWordsTest PRIVATE ${REPO_ROOT}/lib/MediaOverlay)
target_link_libraries(ReadAloudPageWordsTest PRIVATE crosspoint_test_common GTest::gtest_main expat)
gtest_discover_tests(ReadAloudPageWordsTest)

# Media Overlay parsing (clock values, package, SMIL, sentence offsets, the clip planner) and the clip walk.
add_executable(MediaOverlayTest
  MediaOverlayTest.cpp
  ClipWalkerTest.cpp
  ${REPO_ROOT}/lib/MediaOverlay/ClipWalker.cpp
  ${REPO_ROOT}/lib/MediaOverlay/MediaOverlay.cpp
  ${REPO_ROOT}/lib/MediaOverlay/PackageParser.cpp
  ${REPO_ROOT}/lib/MediaOverlay/SmilParser.cpp
  ${REPO_ROOT}/lib/MediaOverlay/SpanIndexer.cpp
  ${REPO_ROOT}/lib/Epub/Epub/htmlEntities.cpp
  ${REPO_ROOT}/lib/FsHelpers/FsHelpers.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)
target_include_directories(MediaOverlayTest PRIVATE
  ${REPO_ROOT}/test/koreader_xpath_resolver/stubs
  ${REPO_ROOT}/test/fs_helpers/stubs
  ${REPO_ROOT}/lib/MediaOverlay
  ${REPO_ROOT}/lib/Audiobook
  ${REPO_ROOT}/lib/Epub
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/lib/Utf8
  ${REPO_ROOT}/lib/XmlParserUtils
)
target_link_libraries(MediaOverlayTest PRIVATE crosspoint_test_common GTest::gtest_main expat)
gtest_discover_tests(MediaOverlayTest)

# The calls that hold the read-aloud highlight watch together, outside its pure rules.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_test(NAME shade_watch_wiring
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_shade_watch_wiring.py)

# The calls that tie each read-aloud panel to its feature.
add_test(NAME panel_wiring
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_panel_wiring.py)

# The control center's one audio card: which card shows, what Confirm acts on, and why no audiobook opens
# under the read-aloud card.
add_test(NAME now_playing_wiring
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_now_playing_wiring.py)

# The log lines of the read-aloud code, so a move between files cannot change, add or drop one unnoticed.
add_test(NAME log_inventory
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_log_inventory.py)

# The voice and the narration engines share only the session and its output: neither names the other.
add_test(NAME engine_separation
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/test_engine_separation.py)
target_sources(ReadAloudPageWordsTest PRIVATE ${REPO_ROOT}/lib/Epub/Epub/hyphenation/HyphenationCommon.cpp)


# Pure speed strategy and 800 ms sample-based highlight lookahead.
add_executable(HighlightLeadTest HighlightLeadTest.cpp)
target_include_directories(HighlightLeadTest PRIVATE
  ${REPO_ROOT}/lib/AudioCore
  ${REPO_ROOT}/lib/ReadAloudText
)
add_test(NAME highlight_lead COMMAND HighlightLeadTest)
