#include <cstdio>

#include "test_suites.h"
#include "test_util.h"

int main() {
  pyinframe_tests::test_value();
  pyinframe_tests::test_regex_matcher();
  pyinframe_tests::test_duration();
  pyinframe_tests::test_config_parsing();
  pyinframe_tests::test_token_resolution();
  pyinframe_tests::test_file_checker();
  pyinframe_tests::test_hash_file();
  pyinframe_tests::test_ipc_process();
  pyinframe_tests::test_ipc_socket();
  pyinframe_tests::test_engine();

  std::printf("ok (%d checks)\n", pyintest::check_count);
  return 0;
}
