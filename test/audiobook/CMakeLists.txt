add_executable(PcmPipelineTest
  PcmPipelineTest.cpp
  ${REPO_ROOT}/lib/Audiobook/PcmPipeline.cpp
  ${REPO_ROOT}/lib/sonic/sonic.c
)

target_include_directories(PcmPipelineTest PRIVATE
  ${REPO_ROOT}/lib/Audiobook
  ${REPO_ROOT}/lib/sonic
)

target_link_libraries(PcmPipelineTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
  m
)

gtest_discover_tests(PcmPipelineTest)

# Vendored upstream source: keep it unmodified and quiet.
set_source_files_properties(${REPO_ROOT}/lib/sonic/sonic.c PROPERTIES COMPILE_OPTIONS "-Wno-unused-parameter")

set(AUDIOBOOK_READER_SOURCES
  ${REPO_ROOT}/lib/Audiobook/ByteSource.cpp
  ${REPO_ROOT}/lib/Audiobook/TrackReader.cpp
  ${REPO_ROOT}/lib/Audiobook/Mp3Reader.cpp
  ${REPO_ROOT}/lib/Audiobook/Mp4Reader.cpp
)

foreach(test_name Mp3ReaderTest Mp4ReaderTest)
  add_executable(${test_name} ${test_name}.cpp ${AUDIOBOOK_READER_SOURCES})
  target_include_directories(${test_name} PRIVATE
    ${REPO_ROOT}/lib/Audiobook
    ${REPO_ROOT}/lib/Memory
  )
  target_compile_definitions(${test_name} PRIVATE
    AUDIOBOOK_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
    CROSSPOINT_TTS=1
  )
  target_link_libraries(${test_name} PRIVATE
    crosspoint_test_common
    GTest::gtest_main
  )
  gtest_discover_tests(${test_name})
endforeach()

# Vendored decoders, built as on the device: faad2 takes its settings from
# lib/faad2/config.h, and minimp3.c sets the minimp3 build options.
file(GLOB FAAD2_SOURCES ${REPO_ROOT}/lib/faad2/libfaad/*.c)
add_library(decoders_host STATIC ${FAAD2_SOURCES} ${REPO_ROOT}/lib/minimp3/src/minimp3.c)
target_include_directories(decoders_host PUBLIC
  ${REPO_ROOT}/lib/faad2/include
  ${REPO_ROOT}/lib/minimp3/src
)
target_include_directories(decoders_host PRIVATE ${REPO_ROOT}/lib/faad2/libfaad)
target_compile_definitions(decoders_host PRIVATE HAVE_CONFIG_H)
target_compile_options(decoders_host PRIVATE -w)

add_executable(DecodeChainTest
  DecodeChainTest.cpp
  ${AUDIOBOOK_READER_SOURCES}
  ${REPO_ROOT}/lib/Audiobook/AudioDecoder.cpp
  ${REPO_ROOT}/lib/Audiobook/PcmPipeline.cpp
  ${REPO_ROOT}/lib/sonic/sonic.c
)
target_include_directories(DecodeChainTest PRIVATE
  ${REPO_ROOT}/lib/Audiobook
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/sonic
)
target_compile_definitions(DecodeChainTest PRIVATE
  AUDIOBOOK_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
)
target_link_libraries(DecodeChainTest PRIVATE
  crosspoint_test_common
  decoders_host
  GTest::gtest_main
  m
)
gtest_discover_tests(DecodeChainTest)

add_executable(EntrySourceTest
  EntrySourceTest.cpp
  ${AUDIOBOOK_READER_SOURCES}
  ${REPO_ROOT}/lib/Audiobook/AudioDecoder.cpp
  ${REPO_ROOT}/lib/MediaOverlay/ClipWalker.cpp
  ${REPO_ROOT}/lib/MediaOverlay/MediaOverlay.cpp
  ${REPO_ROOT}/lib/FsHelpers/FsHelpers.cpp
  ${REPO_ROOT}/lib/Utf8/Utf8.cpp
)
target_include_directories(EntrySourceTest PRIVATE
  ${REPO_ROOT}/test/fs_helpers/stubs
  ${REPO_ROOT}/lib/Audiobook
  ${REPO_ROOT}/lib/MediaOverlay
  ${REPO_ROOT}/lib/FsHelpers
  ${REPO_ROOT}/lib/Memory
  ${REPO_ROOT}/lib/Utf8
)
target_compile_definitions(EntrySourceTest PRIVATE
  AUDIOBOOK_FIXTURE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/fixtures"
  CROSSPOINT_TTS=1
)
target_link_libraries(EntrySourceTest PRIVATE
  crosspoint_test_common
  decoders_host
  GTest::gtest_main
  m
)
gtest_discover_tests(EntrySourceTest)

add_executable(BookModelTest BookModelTest.cpp ${REPO_ROOT}/lib/Audiobook/BookModel.cpp)
target_include_directories(BookModelTest PRIVATE ${REPO_ROOT}/lib/Audiobook)
target_link_libraries(BookModelTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(BookModelTest)

add_executable(AudioOwnerCoreTest AudioOwnerCoreTest.cpp)
target_include_directories(AudioOwnerCoreTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(AudioOwnerCoreTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(AudioOwnerCoreTest)

# The control center's one audio card: which one it shows when it opens.
add_executable(NowPlayingTest NowPlayingTest.cpp)
target_include_directories(NowPlayingTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(NowPlayingTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(NowPlayingTest)

add_executable(NarrationMemoryTest NarrationMemoryTest.cpp)
target_include_directories(NarrationMemoryTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(NarrationMemoryTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(NarrationMemoryTest)

add_executable(SkipNoticeTest SkipNoticeTest.cpp)
target_include_directories(SkipNoticeTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(SkipNoticeTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(SkipNoticeTest)

add_executable(SyncWatchTest SyncWatchTest.cpp)
target_include_directories(SyncWatchTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(SyncWatchTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(SyncWatchTest)

add_executable(PaintGateTest PaintGateTest.cpp)
target_include_directories(PaintGateTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(PaintGateTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(PaintGateTest)

add_executable(ShadeOwedTest ShadeOwedTest.cpp)
target_include_directories(ShadeOwedTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(ShadeOwedTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(ShadeOwedTest)

add_executable(OutputPolicyTest OutputPolicyTest.cpp)
target_include_directories(OutputPolicyTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(OutputPolicyTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(OutputPolicyTest)

add_executable(OutputRulesTest OutputRulesTest.cpp)
target_include_directories(OutputRulesTest PRIVATE ${REPO_ROOT}/lib/AudioCore)
target_link_libraries(OutputRulesTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(OutputRulesTest)

# ArduinoJson as test/plugin_event_budget declares it; that directory is added first, so its
# declaration wins.
FetchContent_Declare(arduinojson GIT_REPOSITORY https://github.com/bblanchon/ArduinoJson.git GIT_TAG v7.4.2
                     SOURCE_SUBDIR no-build)
FetchContent_MakeAvailable(arduinojson)
add_executable(ReadAloudSettingsJsonTest ReadAloudSettingsJsonTest.cpp)
target_include_directories(ReadAloudSettingsJsonTest PRIVATE
  ${REPO_ROOT}/src/audio
  ${REPO_ROOT}/lib/Audiobook
  ${REPO_ROOT}/lib/ReadAloudText
)
target_include_directories(ReadAloudSettingsJsonTest SYSTEM PRIVATE ${arduinojson_SOURCE_DIR}/src)
target_link_libraries(ReadAloudSettingsJsonTest PRIVATE
  crosspoint_test_common
  GTest::gtest_main
)
gtest_discover_tests(ReadAloudSettingsJsonTest)


add_executable(AudioLibraryTest AudioLibraryTest.cpp)
target_include_directories(AudioLibraryTest PRIVATE
  ${REPO_ROOT}/src/activities/settings
  ${REPO_ROOT}/lib/LibraryIndex)
target_link_libraries(AudioLibraryTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(AudioLibraryTest)
