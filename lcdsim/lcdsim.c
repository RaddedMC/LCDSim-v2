#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL2/SDL.h>
#include <SDL2/SDL_image.h>

#include "lcdsim.h"

#ifdef LCDSIM_20x4
    #define WINDOW_WIDTH (400 * LCDSIM_SCALE)
    #define WINDOW_HEIGHT (199 * LCDSIM_SCALE)
#else
    #define WINDOW_WIDTH (331 * LCDSIM_SCALE)
    #define WINDOW_HEIGHT (149 * LCDSIM_SCALE)
#endif

#define LCDSIM_I2C_CLOCK_HZ 100000
#define PCF8574_BITS_PER_TRANSACTION 18
#define PCF8574_WRITES_PER_LCD_BYTE 6
#define PCF8574_NIBBLE_DELAY_US 50
#define HD44780_COMMAND_TIME_US 37
#define HD44780_LONG_COMMAND_TIME_US 1520
#define LCDSIM_MAX_PENDING_INSTRUCTIONS 4096

/*
 * Private variables
 * ==============================================
 */

SDL_Window *sdl_window = NULL;
SDL_Renderer *sdl_screen = NULL;
static Uint64 performance_frequency = 0;

/*
 * Private function protoypes:
 * ==============================================
 */

static void lcdsim_load_image(GraphicUnit *graph_unit);
static void lcdsim_process_pending_instructions(LCDSim *lcdsim, Uint64 now);
static Uint64 lcdsim_instruction_duration(Uint16 instruction);
static void lcdsim_draw_pixels(LCDSim *lcdsim, double elapsed_ms);
static void lcdsim_draw_pixel_text(LCDSim *lcdsim);

/*
 * External functions:
 * ==============================================
 */

LCDSim* LCDSim_Init()
{
    char window_title[30];
    Uint8 vsync_enabled = 1;

    sprintf(window_title, "LCDSim v%s", LCDSIM_VERSION);

    /* Initialize SDL window and screen: */
    if (SDL_Init(SDL_INIT_VIDEO) != 0)
    {
        fprintf(stderr, "LCDSim: SDL initialization failed: %s\n", SDL_GetError());
        return NULL;
    }
    performance_frequency = SDL_GetPerformanceFrequency();
    if (performance_frequency == 0)
    {
        fprintf(stderr, "LCDSim: high-resolution performance counter is unavailable.\n");
        SDL_Quit();
        return NULL;
    }

    sdl_window = SDL_CreateWindow(window_title, SDL_WINDOWPOS_UNDEFINED, SDL_WINDOWPOS_UNDEFINED,
                                    WINDOW_WIDTH, WINDOW_HEIGHT, 0);
    if (sdl_window == NULL)
    {
        fprintf(stderr, "LCDSim: window creation failed: %s\n", SDL_GetError());
        SDL_Quit();
        return NULL;
    }

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");

    sdl_screen = SDL_CreateRenderer(sdl_window, -1,
                                    SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (sdl_screen == NULL)
    {
        fprintf(stderr, "LCDSim: VSync unavailable (%s); falling back to unsynchronized rendering.\n",
                SDL_GetError());
        SDL_ClearError();
        vsync_enabled = 0;
        sdl_screen = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_ACCELERATED);
    }
    if (sdl_screen == NULL)
    {
        fprintf(stderr, "LCDSim: accelerated renderer unavailable (%s); trying software rendering.\n",
                SDL_GetError());
        SDL_ClearError();
        sdl_screen = SDL_CreateRenderer(sdl_window, -1, SDL_RENDERER_SOFTWARE);
    }
    if (sdl_screen == NULL)
    {
        fprintf(stderr, "LCDSim: renderer creation failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(sdl_window);
        sdl_window = NULL;
        SDL_Quit();
        return NULL;
    }

    SDL_UpdateWindowSurface(sdl_window);

    /* Create LCD display: */
    LCDSim* lcdsim = calloc(1, sizeof(LCDSim));

    if (lcdsim == NULL)
    {
        fprintf(stderr, "LCDSim: unable to allocate simulator state.\n");
        SDL_DestroyRenderer(sdl_screen);
        SDL_DestroyWindow(sdl_window);
        sdl_screen = NULL;
        sdl_window = NULL;
        SDL_Quit();
        return NULL;
    }

    lcdsim->gu.screen = sdl_screen;
    lcdsim->vsync_enabled = vsync_enabled;
    HD44780_Init(&lcdsim->mcu, &lcdsim->gu);
    lcdsim_load_image(&lcdsim->gu);
    lcdsim->gu.lcd_pixel_response = calloc(
        NUM_CHARS_LCD * LCD_FONT_WIDTH * LCD_FONT_HEIGHT, sizeof(Uint8));
    if (lcdsim->gu.lcd_pixels == NULL || lcdsim->gu.lcd_pixel_response == NULL
        || lcdsim->gu.image == NULL)
    {
        fprintf(stderr, "LCDSim: unable to initialize LCD display buffers or artwork.\n");
        LCDSim_Destroy(lcdsim);
        SDL_Quit();
        return NULL;
    }

    lcdsim->lastTime = SDL_GetTicks();
    lcdsim->last_pixel_update = SDL_GetPerformanceCounter();
    lcdsim->pixel_text[0] = '\0';
    lcdsim->pixel_text_scale_x = 1;
    lcdsim->pixel_text_scale_y = 1;
    return lcdsim;
}

void LCDSim_Draw(LCDSim *lcdsim)
{
    Uint32 nowTime = SDL_GetTicks();
    Uint64 now = SDL_GetPerformanceCounter();
    double elapsed_ms = (double)(now - lcdsim->last_pixel_update) * 1000.0
        / (double)performance_frequency;
    SDL_Rect display_rect = { 0, 0, WINDOW_WIDTH, WINDOW_HEIGHT };

    lcdsim_process_pending_instructions(lcdsim, now);

    /* Copy image to LCD's screen buffer */
    SDL_RenderCopy(lcdsim->gu.screen, lcdsim->gu.image, NULL, &display_rect);

    if (nowTime - lcdsim->lastTime > 500)
    {
        lcdsim->mcu.LCD_CursorState = !lcdsim->mcu.LCD_CursorState;
        lcdsim->lastTime = nowTime;
    }

    HD44780_Update(&lcdsim->mcu, &lcdsim->gu);
    lcdsim_draw_pixel_text(lcdsim);
    lcdsim_draw_pixels(lcdsim, elapsed_ms);
    lcdsim->last_pixel_update = now;
}

void LCDSim_Instruction(LCDSim *lcdsim, Uint16 instruction)
{
    if (lcdsim == NULL)
    {
        fprintf(stderr, "LCDSim: cannot queue an instruction without an initialized display.\n");
        return;
    }
    if (lcdsim->pending_count >= LCDSIM_MAX_PENDING_INSTRUCTIONS)
    {
        if (!lcdsim->queue_overflow_reported)
        {
            fprintf(stderr, "LCDSim: instruction queue full; new writes are being dropped.\n");
            lcdsim->queue_overflow_reported = 1;
        }
        return;
    }

    LCDSimQueuedInstruction *queued = malloc(sizeof(*queued));
    if (queued == NULL)
    {
        fprintf(stderr, "LCDSim: unable to queue LCD instruction.\n");
        return;
    }

    queued->instruction = instruction;
    queued->enqueued_at = SDL_GetPerformanceCounter();
    queued->next = NULL;
    if (lcdsim->pending_tail == NULL)
        lcdsim->pending_head = queued;
    else
        lcdsim->pending_tail->next = queued;
    lcdsim->pending_tail = queued;
    lcdsim->pending_count++;
}

void LCDSim_SetPixelText(LCDSim *lcdsim, const char *text,
                         Uint8 scale_x, Uint8 scale_y)
{
    if (lcdsim == NULL)
    {
        return;
    }

    if (text == NULL)
    {
        lcdsim->pixel_text[0] = '\0';
        return;
    }

    strncpy(lcdsim->pixel_text, text, sizeof(lcdsim->pixel_text) - 1);
    lcdsim->pixel_text[sizeof(lcdsim->pixel_text) - 1] = '\0';
    lcdsim->pixel_text_scale_x = scale_x == 0 ? 1 : scale_x;
    lcdsim->pixel_text_scale_y = scale_y == 0 ? 1 : scale_y;
}

LCDSim* LCDSim_Destroy(LCDSim *lcdsim)
{
    if (lcdsim == NULL)
        return NULL;

    LCDSimQueuedInstruction *queued = lcdsim->pending_head;
    while (queued != NULL)
    {
        LCDSimQueuedInstruction *next = queued->next;
        free(queued);
        queued = next;
    }
    free(lcdsim->gu.lcd_pixel_response);
    free(lcdsim->gu.lcd_pixels);
    SDL_DestroyTexture(lcdsim->gu.image);
    SDL_DestroyRenderer(sdl_screen);
    SDL_DestroyWindow(sdl_window);
    sdl_screen = NULL;
    sdl_window = NULL;
    free(lcdsim);
    return NULL;
}

static void lcdsim_load_image(GraphicUnit *graph_unit)
{
    #ifdef LCDSIM_20x4
        graph_unit->image = IMG_LoadTexture(graph_unit->screen, LCDSIM_20x4_LCD_GREEN);
    #else
        #ifdef LCDSIM_BLUE
            graph_unit->image = IMG_LoadTexture(graph_unit->screen, LCDSIM_16x2_LCD_BLUE);
        #else
            graph_unit->image = IMG_LoadTexture(graph_unit->screen, LCDSIM_16x2_LCD_GREEN);
        #endif
    #endif

    if (graph_unit->image == NULL)
    {
        printf("Image not found\n");
    }
}

static void lcdsim_process_pending_instructions(LCDSim *lcdsim, Uint64 now)
{
    while (lcdsim->pending_head != NULL)
    {
        LCDSimQueuedInstruction *queued = lcdsim->pending_head;
        Uint64 start_time = queued->enqueued_at;
        if (lcdsim->next_instruction_time > start_time)
            start_time = lcdsim->next_instruction_time;

        Uint64 finish_time = start_time + lcdsim_instruction_duration(queued->instruction);
        if (now < finish_time)
            break;

        HD44780_ParseCMD(&lcdsim->mcu, queued->instruction);
        lcdsim->next_instruction_time = finish_time;
        lcdsim->pending_head = queued->next;
        lcdsim->pending_count--;
        if (lcdsim->pending_head == NULL)
        {
            lcdsim->pending_tail = NULL;
            lcdsim->queue_overflow_reported = 0;
        }
        free(queued);
    }
}

static Uint64 lcdsim_instruction_duration(Uint16 instruction)
{
    Uint64 bus_time_us =
        (PCF8574_WRITES_PER_LCD_BYTE * PCF8574_BITS_PER_TRANSACTION * 1000000ULL)
            / LCDSIM_I2C_CLOCK_HZ
        + 2 * PCF8574_NIBBLE_DELAY_US;
    Uint64 controller_time_us = HD44780_COMMAND_TIME_US;

    if ((instruction & 0x0100) == 0
        && ((instruction & 0x00ff) == 0x01 || (instruction & 0x00ff) == 0x02))
        controller_time_us = HD44780_LONG_COMMAND_TIME_US;

    Uint64 duration_us = bus_time_us > controller_time_us
        ? bus_time_us
        : controller_time_us;
    return (performance_frequency * duration_us) / 1000000ULL;
}

static void lcdsim_draw_pixel_text(LCDSim *lcdsim)
{
    if (lcdsim->pixel_text[0] == '\0')
    {
        return;
    }

    Uint8 scale_x = lcdsim->pixel_text_scale_x;
    Uint8 scale_y = lcdsim->pixel_text_scale_y;
    Uint8 text_length = (Uint8)strnlen(lcdsim->pixel_text,
                                         sizeof(lcdsim->pixel_text));
    Uint16 grid_width = (Uint16)CHARS_PER_LINE * LCD_FONT_WIDTH;
    Uint16 grid_height = (Uint16)(NUM_CHARS_LCD / CHARS_PER_LINE)
        * LCD_FONT_HEIGHT;
    Uint16 text_width = (Uint16)text_length * LCD_FONT_WIDTH * scale_x;
    Uint16 text_height = LCD_FONT_HEIGHT * scale_y;

    if (text_width > grid_width)
    {
        text_width = grid_width;
    }
    if (text_height > grid_height)
    {
        text_height = grid_height;
    }

    Uint16 start_x = text_width < grid_width
        ? (grid_width - text_width) / 2
        : 0;
    Uint16 start_y = text_height < grid_height
        ? (grid_height - text_height) / 2
        : 0;

    memset(lcdsim->gu.lcd_pixels, GREEN,
           NUM_CHARS_LCD * LCD_FONT_WIDTH * LCD_FONT_HEIGHT);

    for (Uint16 dst_y = 0; dst_y < text_height; dst_y++)
    {
        Uint8 source_y = (Uint8)((dst_y / scale_y) % LCD_FONT_HEIGHT);
        Uint16 grid_y = start_y + dst_y;

        for (Uint16 dst_x = 0; dst_x < text_width; dst_x++)
        {
            Uint16 source_x = dst_x / scale_x;
            Uint8 character_index = (Uint8)(source_x / LCD_FONT_WIDTH);
            Uint8 local_x = (Uint8)(source_x % LCD_FONT_WIDTH);

            if (character_index >= text_length)
            {
                continue;
            }

            Uint8 character = (Uint8)lcdsim->pixel_text[character_index];
            if (character >= NUM_CHARACTER_CODES)
            {
                continue;
            }

            Uint8 pattern = lcdsim->mcu.CGROM[character][source_y];
            if ((pattern >> (LCD_FONT_WIDTH - 1 - local_x)) & 0x01)
            {
                Uint16 grid_x = start_x + dst_x;
                Uint8 char_row = (Uint8)(grid_y / LCD_FONT_HEIGHT);
                Uint8 char_column = (Uint8)(grid_x / LCD_FONT_WIDTH);
                Uint8 pixel_column = (Uint8)(grid_x % LCD_FONT_WIDTH);
                Uint8 pixel_row = (Uint8)(grid_y % LCD_FONT_HEIGHT);
                Uint16 char_idx = (Uint16)(char_row * CHARS_PER_LINE
                                           + char_column);
                Uint16 pixel_idx = (Uint16)(pixel_row
                    + pixel_column * LCD_FONT_HEIGHT
                    + char_idx * LCD_FONT_WIDTH * LCD_FONT_HEIGHT);

                lcdsim->gu.lcd_pixels[pixel_idx] = BLACK;
            }
        }
    }
}

static void lcdsim_draw_pixels(LCDSim *lcdsim, double elapsed_ms)
{
    Uint8 char_idx = 0, x = 0, y = 0;
    int pixel_size = PIXEL_SIZE * LCDSIM_SCALE;
    int start_x = (LCD_FONT_WIDTH * PIXEL_SIZE + 1) * LCDSIM_SCALE;
    int start_y = (LCD_FONT_HEIGHT * PIXEL_SIZE + 1) * LCDSIM_SCALE;
    Uint8 row = 0;
    Uint16 idx = 0;

#ifdef LCDSIM_BLUE
    const int on_color[3] = { 213, 224, 247 };
    const int off_color[3] = { 59, 103, 189 };
#else
    const int on_color[3] = { 44, 47, 38 };
    const int off_color[3] = { 125, 159, 50 };
#endif

    for (char_idx = 0; char_idx < NUM_CHARS_LCD; char_idx++)
    {
        row = (uint8_t)(char_idx / CHARS_PER_LINE);

        for (x = 0; x < LCD_FONT_WIDTH; x++)
        {
            for (y = 0; y < LCD_FONT_HEIGHT; y++)
            {
                idx = y + (x * LCD_FONT_HEIGHT) + (char_idx * LCD_FONT_WIDTH * LCD_FONT_HEIGHT);

                int target = lcdsim->gu.lcd_pixels[idx] == BLACK ? 255 : 0;
                int response = lcdsim->gu.lcd_pixel_response[idx];
                int difference = target - response;
                if (difference != 0)
                {
                    int duration_ms = target > response
                        ? LCDSIM_PIXEL_RISE_TIME_MS
                        : LCDSIM_PIXEL_FALL_TIME_MS;
                    if (duration_ms <= 0)
                        response = target;
                    else
                    {
                        int step = (int)(255.0 * elapsed_ms / duration_ms + 0.5);
                        if (step < 1)
                            step = 1;
                        if (step >= abs(difference))
                            response = target;
                        else
                            response += difference > 0 ? step : -step;
                    }
                    lcdsim->gu.lcd_pixel_response[idx] = (Uint8)response;
                }

                int red = off_color[0] + (on_color[0] - off_color[0]) * response / 255;
                int green = off_color[1] + (on_color[1] - off_color[1]) * response / 255;
                int blue = off_color[2] + (on_color[2] - off_color[2]) * response / 255;
                SDL_SetRenderDrawColor(sdl_screen, red, green, blue, SDL_ALPHA_OPAQUE);

                int pixel_x = (MARGIN_LCD_X * LCDSIM_SCALE)
                    + ((char_idx % CHARS_PER_LINE) * start_x) + (x * pixel_size);
                int pixel_y = (MARGIN_LCD_Y * LCDSIM_SCALE)
                    + (row * start_y) + (y * pixel_size);

                SDL_Rect pixel = { pixel_x, pixel_y, pixel_size - 1, pixel_size - 1 };
                SDL_RenderFillRect(sdl_screen, &pixel);
            }
        }
    }
}