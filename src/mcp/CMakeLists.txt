#
# Audacity: A Digital Audio Editor
#

declare_module(mcp)

set(MODULE_QRC resources/mcp.qrc)

set(MODULE_SRC
    ${CMAKE_CURRENT_LIST_DIR}/mcpmodule.cpp
    ${CMAKE_CURRENT_LIST_DIR}/mcpmodule.h
    ${CMAKE_CURRENT_LIST_DIR}/mcpprotocol.h

    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpjson.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpjson.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpserver.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpserver.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpsession.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpsession.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpinteractive.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpinteractive.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpsourcefiles.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpsourcefiles.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpui.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/mcpui.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/recordingpanel.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/recordingpanel.h

    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/originalguard.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/originalguard.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/trackmark.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/trackmark.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/audioanalysis.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/audioanalysis.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/effectdescription.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/effectdescription.h
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/noiseprofile.cpp
    ${CMAKE_CURRENT_LIST_DIR}/internal/au3/noiseprofile.h
)

set(MODULE_USE_UNITY OFF)
set(MODULE_LINK
    au3wrap
    au3-components
    au3-effects
    au3-math
    au3-mixer
    au3-project
    au3-project-history
    au3-project-rate
    au3-realtime-effects
    au3-track
    au3-wave-track
    effects_builtin_collection
    Qt::Network
    Qt::Qml
    Qt::Quick
)

setup_module()

if (NOT OS_IS_WASM)
    add_subdirectory(bridge)
endif()
