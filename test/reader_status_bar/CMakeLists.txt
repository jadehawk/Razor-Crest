add_executable(ReaderStatusBarTest
  ReaderStatusBarTest.cpp
  ${REPO_ROOT}/src/components/ReaderStatusBar.cpp
)
target_include_directories(ReaderStatusBarTest PRIVATE ${REPO_ROOT}/src/components)
target_link_libraries(ReaderStatusBarTest PRIVATE crosspoint_test_common GTest::gtest_main)
gtest_discover_tests(ReaderStatusBarTest)
