#include "lcdsim.h"
#include "avr-hd44780.h"

#include <stdint.h>
#include <string.h>

#define PLAY_WIDTH (LCD_COL_COUNT * LCD_FONT_WIDTH)
#define PLAY_HEIGHT (LCD_ROW_COUNT * LCD_FONT_HEIGHT)
#define PADDLE_HEIGHT 6
#define LEFT_PADDLE_X 2
#define RIGHT_PADDLE_X (PLAY_WIDTH - 2)
#define BALL_STEP_X 2
#define GAME_TICK_MS 180
#define PONG_GLYPH_COUNT 7
#define BALL_GLYPH 4
#define LEFT_BALL_GLYPH 5
#define RIGHT_BALL_GLYPH 6
#define SLEEP_TEXT_INTERVAL_MS 1000

typedef struct {
    int ball_x;
    int ball_y;
    int ball_dx;
    int ball_dy;
    int left_paddle_y;
    int right_paddle_y;
    unsigned int serve_count;
} PongGame;

typedef struct {
    uint8_t screen_known;
    uint8_t cell_codes[LCD_ROW_COUNT][LCD_COL_COUNT];
    uint8_t glyphs[PONG_GLYPH_COUNT][LCD_FONT_HEIGHT];
    uint8_t glyph_valid[PONG_GLYPH_COUNT];
} LCDRenderCache;

static void serve_ball(PongGame *game, int direction)
{
    game->ball_x = PLAY_WIDTH / 2;
    game->ball_y = PLAY_HEIGHT / 2;
    game->ball_dx = direction * BALL_STEP_X;
    game->ball_dy = game->serve_count++ % 2 == 0 ? 1 : -1;
}

static void initialize_game(PongGame *game)
{
    memset(game, 0, sizeof(*game));
    game->left_paddle_y = (PLAY_HEIGHT - PADDLE_HEIGHT) / 2;
    game->right_paddle_y = game->left_paddle_y;
    serve_ball(game, 1);
}

static void move_paddle_toward(int *paddle_y, int target_y)
{
    int max_y = PLAY_HEIGHT - PADDLE_HEIGHT;
    int desired_y = target_y - PADDLE_HEIGHT / 2;
    if (desired_y < 0) {
        desired_y = 0;
    } else if (desired_y > max_y) {
        desired_y = max_y;
    }

    int distance = desired_y - *paddle_y;
    if (distance > 2) {
        distance = 2;
    } else if (distance < -2) {
        distance = -2;
    }
    *paddle_y += distance;
}

static void move_paddles(PongGame *game)
{
    if (game->ball_dx < 0) {
        move_paddle_toward(&game->left_paddle_y, game->ball_y);
    } else {
        move_paddle_toward(&game->right_paddle_y, game->ball_y);
    }
}

static void bounce_from_paddle(PongGame *game, int paddle_y, int hit_y)
{
    int hit_position = hit_y - paddle_y;
    if (hit_position < PADDLE_HEIGHT / 3) {
        game->ball_dy = -1;
    } else if (hit_position >= PADDLE_HEIGHT * 2 / 3) {
        game->ball_dy = 1;
    } else {
        game->ball_dy = -game->ball_dy;
    }
    game->ball_dx = -game->ball_dx;
}

static void update_game(PongGame *game)
{
    move_paddles(game);

    int next_y = game->ball_y + game->ball_dy;
    if (next_y < 0 || next_y >= PLAY_HEIGHT) {
        game->ball_dy = -game->ball_dy;
        next_y = game->ball_y + game->ball_dy;
    }

    int next_x = game->ball_x + game->ball_dx;
    if (game->ball_dx < 0 && next_x <= LEFT_PADDLE_X) {
        if (next_y >= game->left_paddle_y
            && next_y < game->left_paddle_y + PADDLE_HEIGHT) {
            bounce_from_paddle(game, game->left_paddle_y, next_y);
        } else {
            serve_ball(game, 1);
            return;
        }
    } else if (game->ball_dx > 0 && next_x >= RIGHT_PADDLE_X) {
        if (next_y >= game->right_paddle_y
            && next_y < game->right_paddle_y + PADDLE_HEIGHT) {
            bounce_from_paddle(game, game->right_paddle_y, next_y);
        } else {
            serve_ball(game, -1);
            return;
        }
    }

    game->ball_x = next_x;
    game->ball_y = next_y;
}

static void set_glyph_pixel(
    uint8_t glyphs[PONG_GLYPH_COUNT][LCD_FONT_HEIGHT],
    uint8_t glyph, int x, int y)
{
    if (x >= 0 && x < PLAY_WIDTH && y >= 0 && y < PLAY_HEIGHT) {
        uint8_t pixel_row = (uint8_t)(y % LCD_FONT_HEIGHT);
        uint8_t pixel_bit = (uint8_t)(LCD_FONT_WIDTH - 1 - x % LCD_FONT_WIDTH);
        glyphs[glyph][pixel_row] |= (uint8_t)(1U << pixel_bit);
    }
}

static void add_paddle(uint8_t cell_codes[LCD_ROW_COUNT][LCD_COL_COUNT],
                       uint8_t glyphs[PONG_GLYPH_COUNT][LCD_FONT_HEIGHT],
                       uint8_t glyph_used[PONG_GLYPH_COUNT],
                       uint8_t first_glyph,
                       int x, int y)
{
    for (int offset = 0; offset < PADDLE_HEIGHT; offset++) {
        int pixel_y = y + offset;
        uint8_t row = (uint8_t)(pixel_y / LCD_FONT_HEIGHT);
        uint8_t column = (uint8_t)(x / LCD_FONT_WIDTH);
        uint8_t glyph = (uint8_t)(first_glyph + row - y / LCD_FONT_HEIGHT);
        set_glyph_pixel(glyphs, glyph, x, pixel_y);
        glyph_used[glyph] = 1;
        cell_codes[row][column] = glyph;
    }
}

static void write_cell(uint8_t column, uint8_t row, uint8_t value)
{
    lcd_set_cursor(column, row);
    lcd_write(value);
}

static void draw_playfield(const PongGame *game, LCDRenderCache *cache)
{
    uint8_t cell_codes[LCD_ROW_COUNT][LCD_COL_COUNT];
    uint8_t glyphs[PONG_GLYPH_COUNT][LCD_FONT_HEIGHT] = { { 0 } };
    uint8_t glyph_used[PONG_GLYPH_COUNT] = { 0 };
    uint8_t glyph_changed[PONG_GLYPH_COUNT] = { 0 };
    memset(cell_codes, ' ', sizeof(cell_codes));

    add_paddle(cell_codes, glyphs, glyph_used, 0,
               LEFT_PADDLE_X, game->left_paddle_y);
    add_paddle(cell_codes, glyphs, glyph_used, 2,
               RIGHT_PADDLE_X, game->right_paddle_y);

    uint8_t ball_row = (uint8_t)(game->ball_y / LCD_FONT_HEIGHT);
    uint8_t ball_column = (uint8_t)(game->ball_x / LCD_FONT_WIDTH);
    set_glyph_pixel(glyphs, BALL_GLYPH, game->ball_x, game->ball_y);
    uint8_t paddle_glyph = cell_codes[ball_row][ball_column];
    if (paddle_glyph < 4) {
        uint8_t combined_glyph = paddle_glyph < 2
            ? LEFT_BALL_GLYPH
            : RIGHT_BALL_GLYPH;
        for (uint8_t row = 0; row < LCD_FONT_HEIGHT; row++) {
            glyphs[combined_glyph][row] =
                glyphs[paddle_glyph][row] | glyphs[BALL_GLYPH][row];
        }
        glyph_used[combined_glyph] = 1;
        cell_codes[ball_row][ball_column] = combined_glyph;
    } else {
        glyph_used[BALL_GLYPH] = 1;
        cell_codes[ball_row][ball_column] = BALL_GLYPH;
    }

    if (!cache->screen_known) {
        lcd_clear();
        memset(cache->cell_codes, ' ', sizeof(cache->cell_codes));
        cache->screen_known = 1;
    }

    for (uint8_t glyph = 0; glyph < PONG_GLYPH_COUNT; glyph++) {
        if (glyph_used[glyph]
            && (!cache->glyph_valid[glyph]
                || memcmp(cache->glyphs[glyph], glyphs[glyph],
                          LCD_FONT_HEIGHT) != 0)) {
            glyph_changed[glyph] = 1;
        }
    }

    for (uint8_t row = 0; row < LCD_ROW_COUNT; row++) {
        for (uint8_t column = 0; column < LCD_COL_COUNT; column++) {
            uint8_t old_code = cache->cell_codes[row][column];
            if (old_code < PONG_GLYPH_COUNT && glyph_changed[old_code]) {
                write_cell(column, row, ' ');
                cache->cell_codes[row][column] = ' ';
            }
        }
    }

    for (uint8_t glyph = 0; glyph < PONG_GLYPH_COUNT; glyph++) {
        if (glyph_changed[glyph]) {
            lcd_create_char(glyph, glyphs[glyph]);
            memcpy(cache->glyphs[glyph], glyphs[glyph], LCD_FONT_HEIGHT);
            cache->glyph_valid[glyph] = 1;
        }
    }

    for (uint8_t row = 0; row < LCD_ROW_COUNT; row++) {
        for (uint8_t column = 0; column < LCD_COL_COUNT; column++) {
            if (cache->cell_codes[row][column] != cell_codes[row][column]) {
                write_cell(column, row, cell_codes[row][column]);
                cache->cell_codes[row][column] = cell_codes[row][column];
            }
        }
    }
}

int main(void)
{
    static const char *sleep_text[] = { "z", "z z", "z z z" };
    SDL_Event event;
    LCDSim *lcd = LCDSim_Init();
    if (lcd == NULL) {
        return 1;
    }

    lcd_init_lib(lcd);
    lcd_on();
    lcd_disable_cursor();
    lcd_disable_blinking();

    PongGame game;
    initialize_game(&game);
    LCDRenderCache render_cache = { 0 };
    Uint8 sleep_stage = 0;
    Uint32 last_sleep_update = SDL_GetTicks();
    LCDSim_SetPixelText(lcd, sleep_text[sleep_stage], 1, 1);

    Uint8 hold = 1;
    Uint8 redraw = 1;
    Uint32 last_update = SDL_GetTicks();

    while (hold) {
        while (SDL_PollEvent(&event)) {
            if (event.type == SDL_QUIT) {
                hold = 0;
            } else if (event.type == SDL_KEYDOWN) {
                if (event.key.keysym.sym == SDLK_ESCAPE) {
                    hold = 0;
                }
            }
        }

        Uint32 now = SDL_GetTicks();
        if (now - last_sleep_update >= SLEEP_TEXT_INTERVAL_MS) {
            last_sleep_update = now;
            sleep_stage = (sleep_stage + 1) % 3;
            LCDSim_SetPixelText(lcd, sleep_text[sleep_stage], 1, 1);
        }

        if (now - last_update >= GAME_TICK_MS) {
            last_update = now;
            update_game(&game);
            redraw = 1;
        }

        if (redraw) {
            draw_playfield(&game, &render_cache);
            redraw = 0;
        }

        LCDSim_Draw(lcd);
        SDL_RenderPresent(lcd->gu.screen);
        if (!lcd->vsync_enabled) {
            SDL_Delay(1);
        }
    }

    lcd = LCDSim_Destroy(lcd);
    SDL_Quit();
    return 0;
}
