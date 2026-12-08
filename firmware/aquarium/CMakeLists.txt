##
# @file CMakeLists.txt
# @brief ki-board-aquarium: Ki-board Aquarium (cyber fish tank) firmware.
#

set(APP_PATH ${CMAKE_CURRENT_LIST_DIR})

aux_source_directory(${APP_PATH}/src APP_SRCS)

# One version source: the VERSION file
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${APP_PATH}/VERSION)
file(READ ${APP_PATH}/VERSION AQ_FW_VERSION)
string(STRIP "${AQ_FW_VERSION}" AQ_FW_VERSION)

add_library(${EXAMPLE_LIB})
target_compile_definitions(${EXAMPLE_LIB} PRIVATE AQ_FW_VERSION="${AQ_FW_VERSION}")
target_sources(${EXAMPLE_LIB}
    PRIVATE
        ${APP_SRCS}
)
target_include_directories(${EXAMPLE_LIB}
    PRIVATE
        ${APP_PATH}/include
)
