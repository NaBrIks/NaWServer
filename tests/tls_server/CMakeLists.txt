cmake_minimum_required(VERSION 3.20)
project(NaWServerTlsFixture LANGUAGES CXX)

option(NAWSERVER_TLS_SERVER "Use TLS in the loopback test server" OFF)
include(../../cmake/NaWServer.cmake)
set(fixture_features MANAGED NO_AUTH NO_CLIENT_QUOTAS NO_API_KEYS)
if(NAWSERVER_TLS_SERVER)
    list(APPEND fixture_features TLS_SERVER)
endif()
nawserver_add_library(nawserver_tls_fixture ${fixture_features})

add_executable(nawserver_tls_test_server server.cpp)
target_link_libraries(nawserver_tls_test_server PRIVATE nawserver_tls_fixture)
