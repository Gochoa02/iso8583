# CMake generated Testfile for 
# Source directory: /root/ISO8583
# Build directory: /root/ISO8583/build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test(parser_fixed "/root/ISO8583/build/parser_tests" "fixed")
set_tests_properties(parser_fixed PROPERTIES  _BACKTRACE_TRIPLES "/root/ISO8583/CMakeLists.txt;33;add_test;/root/ISO8583/CMakeLists.txt;0;")
add_test(parser_llvar "/root/ISO8583/build/parser_tests" "llvar")
set_tests_properties(parser_llvar PROPERTIES  _BACKTRACE_TRIPLES "/root/ISO8583/CMakeLists.txt;33;add_test;/root/ISO8583/CMakeLists.txt;0;")
add_test(parser_lllvar "/root/ISO8583/build/parser_tests" "lllvar")
set_tests_properties(parser_lllvar PROPERTIES  _BACKTRACE_TRIPLES "/root/ISO8583/CMakeLists.txt;33;add_test;/root/ISO8583/CMakeLists.txt;0;")
add_test(parser_bitmap "/root/ISO8583/build/parser_tests" "bitmap")
set_tests_properties(parser_bitmap PROPERTIES  _BACKTRACE_TRIPLES "/root/ISO8583/CMakeLists.txt;33;add_test;/root/ISO8583/CMakeLists.txt;0;")
add_test(parser_message "/root/ISO8583/build/parser_tests" "message")
set_tests_properties(parser_message PROPERTIES  _BACKTRACE_TRIPLES "/root/ISO8583/CMakeLists.txt;33;add_test;/root/ISO8583/CMakeLists.txt;0;")
