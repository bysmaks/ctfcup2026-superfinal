cmake_minimum_required(VERSION 3.16)
project(controllerd CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug)
endif()
add_compile_options(-O0 -g -Wall -Wextra -fno-stack-protector -fno-pie)
add_link_options(-no-pie)
if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64)")
    add_compile_options(-mbranch-protection=none)  # иначе PAC ломает ret2win
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(GRPCPP REQUIRED grpc++ grpc protobuf)
find_library(GRPCPP_REFLECTION NAMES grpc++_reflection REQUIRED)

find_program(PROTOC_EXECUTABLE NAMES protoc REQUIRED)
find_program(GRPC_CPP_PLUGIN NAMES grpc_cpp_plugin REQUIRED)

set(PROTO_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../proto)
set(GEN_DIR ${CMAKE_BINARY_DIR}/gen)
file(MAKE_DIRECTORY ${GEN_DIR})

set(PROTO_FILES ${PROTO_DIR}/controller/v1/controller.proto
                ${PROTO_DIR}/controller/v1/maintenance.proto)

set(GEN_SRCS)
set(GEN_HDRS)
foreach(proto ${PROTO_FILES})
    get_filename_component(name ${proto} NAME_WE)
    list(APPEND GEN_SRCS ${GEN_DIR}/controller/v1/${name}.pb.cc
                         ${GEN_DIR}/controller/v1/${name}.grpc.pb.cc)
    list(APPEND GEN_HDRS ${GEN_DIR}/controller/v1/${name}.pb.h
                         ${GEN_DIR}/controller/v1/${name}.grpc.pb.h)
endforeach()

add_custom_command(
    OUTPUT ${GEN_SRCS} ${GEN_HDRS}
    COMMAND ${PROTOC_EXECUTABLE}
            --proto_path=${PROTO_DIR}
            --cpp_out=${GEN_DIR}
            --plugin=protoc-gen-grpc=${GRPC_CPP_PLUGIN}
            --grpc_out=${GEN_DIR}
            ${PROTO_FILES}
    DEPENDS ${PROTO_FILES}
    COMMENT "Generating protobuf/gRPC sources")

add_library(pb2 STATIC ${GEN_SRCS})
target_include_directories(pb2 PUBLIC ${GEN_DIR})
target_link_libraries(pb2 PUBLIC ${GRPCPP_LINK_LIBRARIES} ${GRPCPP_REFLECTION})

add_executable(controllerd
    src/main.cpp
    src/serial_arm.cpp
    src/arm_link.cpp
    src/control_service.cpp
    src/maintenance_api.cpp
    src/job_store.cpp
    src/gcode_client.cpp
    src/http_fetcher.cpp
    src/validator.cpp)
target_include_directories(controllerd PRIVATE src)
target_link_libraries(controllerd PRIVATE pb2 pthread)
