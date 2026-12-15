set(RWN_PLUGIN_HEADER_COMMIT "ae629f2a35d8ac389bd2c09d64c3f2400140164f")
set(RWN_PLUGIN_HEADER_SHA256 "ac79fcdebe4bc963ad601e9ed5f2c832bc7b381f66c2854dfbae3304f973cc77")

set(RWN_PLUGIN_HEADER "" CACHE FILEPATH "Local resowolution_provider_plugin.h to build against instead of downloading it")

set(RWN_PLUGIN_INCLUDE_DIR "${CMAKE_BINARY_DIR}/plugin-include")
set(rwn_plugin_header_out "${RWN_PLUGIN_INCLUDE_DIR}/resowolution_provider_plugin.h")

if(RWN_PLUGIN_HEADER)
    if(NOT EXISTS "${RWN_PLUGIN_HEADER}")
        message(FATAL_ERROR "RWN_PLUGIN_HEADER points at a missing file: ${RWN_PLUGIN_HEADER}")
    endif()
    configure_file("${RWN_PLUGIN_HEADER}" "${rwn_plugin_header_out}" COPYONLY)

    # Git may check the header out with CRLF endings, so hash it as LF.
    # Only warn: a locally edited header is the point of the override.
    file(READ "${RWN_PLUGIN_HEADER}" rwn_plugin_header_text)
    string(REPLACE "\r\n" "\n" rwn_plugin_header_text "${rwn_plugin_header_text}")
    string(SHA256 rwn_plugin_header_hash "${rwn_plugin_header_text}")
    if(NOT rwn_plugin_header_hash STREQUAL RWN_PLUGIN_HEADER_SHA256)
        message(WARNING "${RWN_PLUGIN_HEADER} differs from the header pinned at ResOwOlution ${RWN_PLUGIN_HEADER_COMMIT}")
    endif()
    return()
endif()

file(DOWNLOAD
    "https://raw.githubusercontent.com/Deftu/ResOwOlution/${RWN_PLUGIN_HEADER_COMMIT}/native/include/resowolution_provider_plugin.h"
    "${rwn_plugin_header_out}"
    EXPECTED_HASH "SHA256=${RWN_PLUGIN_HEADER_SHA256}"
    TLS_VERIFY ON
    STATUS rwn_plugin_header_status
)
list(GET rwn_plugin_header_status 0 rwn_plugin_header_code)
if(NOT rwn_plugin_header_code EQUAL 0)
    list(GET rwn_plugin_header_status 1 rwn_plugin_header_message)
    message(FATAL_ERROR "Couldn't download the ResOwOlution plugin header: ${rwn_plugin_header_message}")
endif()
