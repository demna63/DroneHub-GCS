# Commands from a test program on stdin (TestDriver.cc). Only with -DDRONEHUB_TEST_DRIVER=ON; the source
# is not compiled otherwise. tools/check-no-test-driver.sh proves it for what is released.
target_sources(${CMAKE_PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/TestDriver.cc)
