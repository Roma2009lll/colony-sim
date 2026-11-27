add_executable(colony_cli
    main.cpp
)

target_compile_features(colony_cli PRIVATE cxx_std_20)

target_link_libraries(colony_cli
    PRIVATE
    colony_core
)

set_project_warnings(colony_cli)

if(COLONY_SANITIZER AND NOT COLONY_SANITIZER STREQUAL "none")
    enable_sanitizers(colony_cli "${COLONY_SANITIZER}")
endif()
