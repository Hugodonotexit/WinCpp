# What every windowed WinCpp program shares: the style from the settings file, window and control helpers, the theme.
add_library(wincpp-ui STATIC src/anim.cpp src/dialogs.cpp src/glass.cpp src/gpu.cpp src/lists.cpp src/look.cpp src/place.cpp src/scroll.cpp src/style.cpp src/surface.cpp src/theme.cpp src/ui.cpp)
wincpp_target_defaults(wincpp-ui)
target_include_directories(wincpp-ui PUBLIC include)
target_link_libraries(wincpp-ui PUBLIC wincpp-common PRIVATE user32 gdi32 comctl32 uxtheme dwmapi comdlg32 gdiplus d3d11 d2d1 dwrite dxgi dcomp d3dcompiler)
