cmake_minimum_required(VERSION 3.20)
project(NaWServerTlsClientFixture LANGUAGES CXX)

option(NAWSERVER_TLS_CLIENT "Use Mbed TLS in the outgoing WebSocket fixture" OFF)
include(../../cmake/NaWServerWSClient.cmake)
if(NAWSERVER_TLS_CLIENT)
    nawserver_add_wsclient(nawserver_tls_client_fixture TLS_CLIENT)
else()
    nawserver_add_wsclient(nawserver_tls_client_fixture)
endif()

add_executable(nawserver_ws_client_probe probe.cpp)
target_link_libraries(nawserver_ws_client_probe PRIVATE nawserver_tls_client_fixture)
