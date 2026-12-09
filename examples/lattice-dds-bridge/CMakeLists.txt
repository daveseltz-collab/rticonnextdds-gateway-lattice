cmake_minimum_required(VERSION 3.14)

add_executable(lattice_dds_app
    srcCxx/lattice_dds_app.cpp
)
target_compile_features(lattice_dds_app PRIVATE cxx_std_17)
target_compile_definitions(lattice_dds_app PRIVATE
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    ${CONNEXTDDS_COMPILE_DEFINITIONS}
)
target_link_libraries(lattice_dds_app PRIVATE
    RTIConnextDDS::cpp2_api
)

add_executable(lattice_mock_server
    srcCxx/lattice_mock_server.cpp
)
target_compile_features(lattice_mock_server PRIVATE cxx_std_17)
target_link_libraries(lattice_mock_server PRIVATE
    rtilatticeadapter_core
)

add_custom_target(sync_lattice_example_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/lattice_dds_types.xml"
        "$<TARGET_FILE_DIR:lattice_dds_app>/lattice_dds_types.xml"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/lattice_to_dds_raw.xml"
        "$<TARGET_FILE_DIR:lattice_dds_app>/lattice_to_dds_raw.xml"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/lattice_to_dds_protobuf.xml"
        "$<TARGET_FILE_DIR:lattice_dds_app>/lattice_to_dds_protobuf.xml"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_SOURCE_DIR}/proto/lattice_sdk.pbdesc"
        "$<TARGET_FILE_DIR:lattice_dds_app>/lattice_sdk.pbdesc"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "$<TARGET_FILE:rtilatticeadapter>"
        "$<TARGET_FILE_DIR:lattice_dds_app>"
    DEPENDS
        lattice_dds_app
        rtilatticeadapter
        "${CMAKE_CURRENT_SOURCE_DIR}/lattice_dds_types.xml"
        "${CMAKE_CURRENT_SOURCE_DIR}/lattice_to_dds_raw.xml"
        "${CMAKE_CURRENT_SOURCE_DIR}/lattice_to_dds_protobuf.xml"
        "${CMAKE_SOURCE_DIR}/proto/lattice_sdk.pbdesc"
)
