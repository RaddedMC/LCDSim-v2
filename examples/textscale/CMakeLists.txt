add_executable(textscale "textscale.c")

target_link_libraries(textscale PRIVATE ${SDL2_LIBRARIES})
target_link_libraries(textscale PRIVATE ${SDL2_IMAGE_LIBRARIES})
target_link_libraries(textscale PRIVATE lcdsim)
target_link_libraries(textscale PRIVATE avr-hd44780)