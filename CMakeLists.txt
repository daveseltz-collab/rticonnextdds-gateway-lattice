cmake_minimum_required(VERSION 3.14)
project(rticonnextdds_gateway_lattice VERSION 1.0.0 LANGUAGES CXX)

option(RTIGATEWAY_ENABLE_TESTS "Build unit tests for rtilatticeadapter" ON)
option(RTIGATEWAY_ENABLE_EXAMPLES "Build and install Routing Service Lattice examples" ON)
option(RTIGATEWAY_ENABLE_DOCS "Build HTML documentation with Sphinx" OFF)

if(NOT DEFINED CONNEXTDDS_DIR)
    if(DEFINED RTI_CONNEXTDDS_DIR)
        set(CONNEXTDDS_DIR "${RTI_CONNEXTDDS_DIR}")
    elseif(DEFINED ENV{CONNEXTDDS_DIR})
        set(CONNEXTDDS_DIR "$ENV{CONNEXTDDS_DIR}")
    elseif(DEFINED ENV{NDDSHOME})
        set(CONNEXTDDS_DIR "$ENV{NDDSHOME}")
    else()
        message(FATAL_ERROR "Set CONNEXTDDS_DIR or NDDSHOME to your RTI Connext DDS installation.")
    endif()
endif()
file(TO_CMAKE_PATH "${CONNEXTDDS_DIR}" CONNEXTDDS_DIR)

if(NOT DEFINED CONNEXTDDS_ARCH AND EXISTS "${CONNEXTDDS_DIR}/lib")
    file(GLOB _connext_arch_dirs LIST_DIRECTORIES true "${CONNEXTDDS_DIR}/lib/*")
    foreach(_cand IN LISTS _connext_arch_dirs)
        if(IS_DIRECTORY "${_cand}")
            file(GLOB _ndds_libs "${_cand}/*nddscore*")
            if(_ndds_libs)
                get_filename_component(CONNEXTDDS_ARCH "${_cand}" NAME)
                break()
            endif()
        endif()
    endforeach()
endif()

list(APPEND CMAKE_MODULE_PATH "${CONNEXTDDS_DIR}/resource/cmake")
find_package(RTIConnextDDS "7.3.0" REQUIRED COMPONENTS core routing_service)
find_package(gRPC CONFIG REQUIRED)

add_library(rtilatticeadapter_core STATIC
    src/LatticeEnvelope.cpp
    src/LatticeConnection.cpp
)
target_compile_features(rtilatticeadapter_core PUBLIC cxx_std_17)
set_target_properties(rtilatticeadapter_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rtilatticeadapter_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
)
target_compile_definitions(rtilatticeadapter_core PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    _WIN32_WINNT=0x0A00
    ${CONNEXTDDS_COMPILE_DEFINITIONS}
)
target_link_libraries(rtilatticeadapter_core PUBLIC
    RTIConnextDDS::routing_service_cpp2
    gRPC::grpc++
)

add_library(rtilatticeadapter SHARED
    src/LatticeAdapterPlugin.cpp
)
set_target_properties(rtilatticeadapter PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    DEBUG_POSTFIX "d"
    PREFIX "${CMAKE_SHARED_LIBRARY_PREFIX}"
)
if(WIN32)
    set_target_properties(rtilatticeadapter PROPERTIES PREFIX "")
endif()
target_link_libraries(rtilatticeadapter PRIVATE rtilatticeadapter_core)

include(GNUInstallDirs)
install(TARGETS rtilatticeadapter
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(DIRECTORY idl/ DESTINATION "${CMAKE_INSTALL_DATADIR}/rti_gateway_lattice/idl")
install(DIRECTORY proto/ DESTINATION "${CMAKE_INSTALL_DATADIR}/rti_gateway_lattice/proto")

if(RTIGATEWAY_ENABLE_EXAMPLES)
    add_subdirectory(examples)
    install(DIRECTORY examples/ DESTINATION "${CMAKE_INSTALL_DATADIR}/rti_gateway_lattice/examples")
endif()

if(RTIGATEWAY_ENABLE_DOCS)
    find_program(SPHINX_EXECUTABLE NAMES sphinx-build REQUIRED)
    add_custom_target(rtilatticeadapter_docs ALL
        COMMAND "${SPHINX_EXECUTABLE}" -b html
            "${CMAKE_CURRENT_SOURCE_DIR}/doc"
            "${CMAKE_CURRENT_BINARY_DIR}/doc/html"
        COMMENT "Building RTI Routing Service Lattice Adapter HTML documentation"
    )
    install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/doc/html/"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}"
    )
endif()

if(RTIGATEWAY_ENABLE_TESTS)
    enable_testing()
    add_executable(test_lattice_adapter test/test_lattice_adapter.cpp)
    target_link_libraries(test_lattice_adapter PRIVATE rtilatticeadapter_core)
    add_test(NAME LatticeAdapterGrpcTransportAndStreams COMMAND test_lattice_adapter)
endif()
