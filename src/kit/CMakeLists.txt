# Shared Material You kit (theme maths + Qt widgets). Copied from rrachitp/pixelboy and extended.
if(NOT DEFINED KIT_WARNINGS)
  set(KIT_WARNINGS "")
endif()

add_library(kit_theme STATIC theme/mcu.cpp theme/mcu.h theme/theme.cpp theme/theme.h)
target_include_directories(kit_theme PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(kit_theme PUBLIC cxx_std_20)
target_compile_options(kit_theme PRIVATE ${KIT_WARNINGS})

if(TARGET Qt6::Widgets)
  add_library(kit_ui STATIC
    ui/Charts.cpp ui/Charts.h ui/Icons.h ui/Shell.cpp ui/Shell.h ui/Theme.cpp ui/Theme.h ui/Widgets.cpp ui/Widgets.h)
  set_target_properties(kit_ui PROPERTIES AUTOMOC ON)
  target_link_libraries(kit_ui PUBLIC kit_theme Qt6::Widgets Qt6::Svg)
  target_include_directories(kit_ui PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_SOURCE_DIR}/ui)
  target_compile_options(kit_ui PRIVATE ${KIT_UI_WARNINGS})
  if(WIN32)
    target_link_libraries(kit_ui PUBLIC dwmapi shell32)
    target_compile_definitions(kit_ui PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN)
  endif()
endif()
