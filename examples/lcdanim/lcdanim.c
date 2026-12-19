#include "lcdsim.h"
#include "avr-hd44780.h"

int main (int argc, char** argv)
{
    SDL_Event event;
    LCDSim *lcd = NULL;
    Uint8 hold = 1;
    Uint8 scale_x = 1;
    Uint8 scale_y = 1;
    Uint8 hold_frames = 0;
    Uint8 scale_state = 0;
    Uint32 last_update;
    const char *text = "Hello World!";

    /* Initialize the LCD object */
    lcd = LCDSim_Init();
    if (lcd == NULL) {
        return 1;
    }

    lcd_init_lib(lcd);
    lcd_on();
    lcd_disable_cursor();
    lcd_disable_blinking();
    lcd_clear();
    LCDSim_SetPixelText(lcd, text, scale_x, scale_y);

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
            last_update = now;

            hold_frames++;
            if (hold_frames >= 25) {
                scale_state = (scale_state + 1) % 3;
                hold_frames = 0;

                if (scale_state == 0) {
                    scale_x = 1;
                    scale_y = 1;
                } else if (scale_state == 1) {
                    scale_x = 1;
                    scale_y = 2;
                } else {
                    scale_x = 2;
                    scale_y = 2;
                }
            }

            LCDSim_SetPixelText(lcd, text, scale_x, scale_y);
        }

        /* Draw the LCD on window */
        LCDSim_Draw(lcd);

        SDL_RenderPresent(lcd->gu.screen);
        if (!lcd->vsync_enabled) {
            SDL_Delay(1);
        }
    }

    lcd = LCDSim_Destroy(lcd);
    SDL_Quit();
}