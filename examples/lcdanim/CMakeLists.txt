add_executable(lcdanim "lcdanim.c")

target_link_libraries(lcdanim PRIVATE ${SDL2_LIBRARIES})
target_link_libraries(lcdanim PRIVATE ${SDL2_IMAGE_LIBRARIES})
target_link_libraries(lcdanim PRIVATE lcdsim)
target_link_libraries(lcdanim PRIVATE avr-hd44780)