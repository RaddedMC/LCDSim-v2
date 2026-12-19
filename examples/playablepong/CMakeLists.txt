add_executable(playablepong "playablepong.c")

target_link_libraries(playablepong PRIVATE ${SDL2_LIBRARIES})
target_link_libraries(playablepong PRIVATE ${SDL2_IMAGE_LIBRARIES})
target_link_libraries(playablepong PRIVATE lcdsim)
target_link_libraries(playablepong PRIVATE avr-hd44780)