add_executable(pongsleep "pongsleep.c")

target_link_libraries(pongsleep PRIVATE ${SDL2_LIBRARIES})
target_link_libraries(pongsleep PRIVATE ${SDL2_IMAGE_LIBRARIES})
target_link_libraries(pongsleep PRIVATE lcdsim)
target_link_libraries(pongsleep PRIVATE avr-hd44780)