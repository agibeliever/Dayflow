cmake_minimum_required(VERSION 3.24)
project(DayflowWin LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(dayflow_recorder
    src/main.cpp
)

target_link_libraries(dayflow_recorder PRIVATE
    Gdiplus
    Shell32
    Ole32
)

# Uncomment the block below when you switch to Desktop Duplication or Media Foundation APIs.
# target_link_libraries(dayflow_recorder PRIVATE
#     d3d11
#     dxgi
#     mfplat
#     mfreadwrite
#     mfuuid
#     ole32
# )
