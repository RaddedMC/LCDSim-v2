add_executable(progress_bar "progress_bar.c")

target_link_libraries(progress_bar PRIVATE ${SDL2_LIBRARIES})
target_link_libraries(progress_bar PRIVATE ${SDL2_IMAGE_LIBRARIES})
target_link_libraries(progress_bar PRIVATE lcdsim)
target_link_libraries(progress_bar PRIVATE avr-hd44780)