add_executable(pong "pong.c")

target_link_libraries(pong PRIVATE ${SDL2_LIBRARIES})
target_link_libraries(pong PRIVATE ${SDL2_IMAGE_LIBRARIES})
target_link_libraries(pong PRIVATE lcdsim)
target_link_libraries(pong PRIVATE avr-hd44780)