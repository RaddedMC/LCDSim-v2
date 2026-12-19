#include "lcdsim.h"
#include "avr-hd44780.h"

int main (int argc, char** argv)
{
    SDL_Event event;
    LCDSim *lcd = NULL;
    Uint8 hold = 1;
    Uint8 progress = 0;
    Uint32 last_update;
    static uint8_t bar_segments[5][8] = {
        { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10 },
        { 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18 },
        { 0x1c, 0x1c, 0x1c, 0x1c, 0x1c, 0x1c, 0x1c, 0x1c },
        { 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e, 0x1e },
        { 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f }
    };

    /* Initialize the LCD object */
    lcd = LCDSim_Init();

    lcd_init_lib(lcd);
    lcd_on();
    lcd_disable_cursor();
    lcd_disable_blinking();

    for (uint8_t i = 0; i < 5; i++) {
        lcd_create_char(i + 1, bar_segments[i]);
    }

    last_update = SDL_GetTicks();

    /* Run the program until the close button hasn't been pressed */
    while (hold) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                hold = 0;
            }
        }

        Uint32 now = SDL_GetTicks();
        if (now - last_update >= 40) {
            progress++;
            if (progress > LCD_COL_COUNT * 5) {
                progress = 0;
            }
            last_update = now;

            lcd_set_cursor(0, 0);
            lcd_printf("Progress: %3u%%",
                       (unsigned int)(progress * 100 / (LCD_COL_COUNT * 5)));

            lcd_set_cursor(0, 1);
            for (uint8_t column = 0; column < LCD_COL_COUNT; column++) {
                if (progress <= column * 5) {
                    lcd_write(' ');
                } else if (progress - column * 5 >= 5) {
                    lcd_write(5);
                } else {
                    lcd_write(progress - column * 5);
                }
            }
        }

        /* Draw the LCD on window */
        LCDSim_Draw(lcd);

        /* Refresh the window at 50 FPS */
        SDL_RenderPresent(lcd->gu.screen);
        SDL_Delay(20);
    }

    lcd = LCDSim_Destroy(lcd);
    SDL_Quit();
}