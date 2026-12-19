#include "lcdsim.h"
#include "avr-hd44780.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PLAY_WIDTH (LCD_COL_COUNT * LCD_FONT_WIDTH)
#define PLAY_HEIGHT (LCD_ROW_COUNT * LCD_FONT_HEIGHT)
#define PADDLE_HEIGHT 6
#define LEFT_PADDLE_X 2
#define RIGHT_PADDLE_X (PLAY_WIDTH - 2)
#define BALL_STEP_X 2
#define GAME_TICK_MS 180
#define POINT_PAUSE_MS 1000
#define WINNING_SCORE 5

typedef enum {
    GAME_READY,
    GAME_PLAYING,
    GAME_POINT_PAUSE,
    GAME_OVER
} GameMode;

typedef struct {
    int ball_x;
    int ball_y;
    int ball_dx;
    int ball_dy;
    int left_paddle_y;
    int right_paddle_y;
    int serve_direction;
    unsigned int player_score;
    unsigned int cpu_score;
    Uint32 mode_until;
    Uint8 move_up;
    Uint8 move_down;
    GameMode mode;
} PongGame;

typedef struct {
    uint8_t screen_known;
    uint8_t cell_codes[LCD_ROW_COUNT][LCD_COL_COUNT];
    uint8_t glyphs[5][LCD_FONT_HEIGHT];
    uint8_t glyph_valid[5];
} LCDRenderCache;

static void write_line(uint8_t row, const char *text)
{
    size_t length = strlen(text);
    if (length > LCD_COL_COUNT) {
        length = LCD_COL_COUNT;
    }

    lcd_set_cursor(0, row);
    for (uint8_t column = 0; column < LCD_COL_COUNT; column++) {
        lcd_write(column < length ? (uint8_t)text[column] : ' ');
    }
}

static void draw_message(const char *line0, const char *line1)
{
    write_line(0, line0);
    write_line(1, line1);
}

static void reset_match(PongGame *game)
{
    memset(game, 0, sizeof(*game));
    game->mode = GAME_READY;
    game->left_paddle_y = (PLAY_HEIGHT - PADDLE_HEIGHT) / 2;
    game->right_paddle_y = game->left_paddle_y;
}

static void start_ball(PongGame *game, int direction)
{
    game->ball_x = PLAY_WIDTH / 2;
    game->ball_y = PLAY_HEIGHT / 2;
    game->ball_dx = direction * BALL_STEP_X;
    game->ball_dy = (game->player_score + game->cpu_score) % 2 == 0 ? 1 : -1;
    game->mode = GAME_PLAYING;
}

static void start_game(PongGame *game)
{
    start_ball(game, 1);
}

static void move_paddles(PongGame *game)
{
    if (game->move_up && !game->move_down && game->left_paddle_y > 0) {
        game->left_paddle_y -= game->left_paddle_y < 2 ? game->left_paddle_y : 2;
    } else if (game->move_down && !game->move_up
               && game->left_paddle_y < PLAY_HEIGHT - PADDLE_HEIGHT) {
        int remaining = PLAY_HEIGHT - PADDLE_HEIGHT - game->left_paddle_y;
        game->left_paddle_y += remaining < 2 ? remaining : 2;
    }

    if (game->ball_dx > 0) {
        int paddle_center = game->right_paddle_y + PADDLE_HEIGHT / 2;
        if (paddle_center < game->ball_y
            && game->right_paddle_y < PLAY_HEIGHT - PADDLE_HEIGHT) {
            int remaining = PLAY_HEIGHT - PADDLE_HEIGHT - game->right_paddle_y;
            game->right_paddle_y += remaining < 2 ? remaining : 2;
        } else if (paddle_center > game->ball_y && game->right_paddle_y > 0) {
            game->right_paddle_y -= game->right_paddle_y < 2
                ? game->right_paddle_y : 2;
        }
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

static void award_point(PongGame *game, Uint8 player_scored, Uint32 now)
{
    if (player_scored) {
        game->player_score++;
        game->serve_direction = 1;
    } else {
        game->cpu_score++;
        game->serve_direction = -1;
    }

    if (game->player_score >= WINNING_SCORE
        || game->cpu_score >= WINNING_SCORE) {
        game->mode = GAME_OVER;
    } else {
        game->mode = GAME_POINT_PAUSE;
        game->mode_until = now + POINT_PAUSE_MS;
    }
}

static void update_game(PongGame *game, Uint32 now)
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
            award_point(game, 0, now);
            return;
        }
    } else if (game->ball_dx > 0 && next_x >= RIGHT_PADDLE_X) {
        if (next_y >= game->right_paddle_y
            && next_y < game->right_paddle_y + PADDLE_HEIGHT) {
            bounce_from_paddle(game, game->right_paddle_y, next_y);
        } else {
            award_point(game, 1, now);
            return;
        }
    }

    game->ball_x = next_x;
    game->ball_y = next_y;
}

static void set_glyph_pixel(uint8_t glyphs[5][LCD_FONT_HEIGHT], uint8_t glyph,
                            int x, int y)
{
    if (x >= 0 && x < PLAY_WIDTH && y >= 0 && y < PLAY_HEIGHT) {
        uint8_t pixel_row = (uint8_t)(y % LCD_FONT_HEIGHT);
        uint8_t pixel_bit = (uint8_t)(LCD_FONT_WIDTH - 1 - x % LCD_FONT_WIDTH);
        glyphs[glyph][pixel_row] |= (uint8_t)(1U << pixel_bit);
    }
}

static void add_paddle(uint8_t cell_codes[LCD_ROW_COUNT][LCD_COL_COUNT],
                       uint8_t glyphs[5][LCD_FONT_HEIGHT],
                       uint8_t glyph_used[5], uint8_t first_glyph,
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
    uint8_t glyphs[5][LCD_FONT_HEIGHT] = { { 0 } };
    uint8_t glyph_used[5] = { 0 };
    uint8_t glyph_changed[5] = { 0 };
    memset(cell_codes, ' ', sizeof(cell_codes));

    add_paddle(cell_codes, glyphs, glyph_used, 0,
               LEFT_PADDLE_X, game->left_paddle_y);
    add_paddle(cell_codes, glyphs, glyph_used, 2,
               RIGHT_PADDLE_X, game->right_paddle_y);

    uint8_t ball_row = (uint8_t)(game->ball_y / LCD_FONT_HEIGHT);
    uint8_t ball_column = (uint8_t)(game->ball_x / LCD_FONT_WIDTH);
    set_glyph_pixel(glyphs, 4, game->ball_x, game->ball_y);
    glyph_used[4] = 1;
    cell_codes[ball_row][ball_column] = 4;

    if (!cache->screen_known) {
        lcd_clear();
        memset(cache->cell_codes, ' ', sizeof(cache->cell_codes));
        cache->screen_known = 1;
    }

    for (uint8_t glyph = 0; glyph < 5; glyph++) {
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
            if (old_code < 5 && glyph_changed[old_code]) {
                write_cell(column, row, ' ');
                cache->cell_codes[row][column] = ' ';
            }
        }
    }

    for (uint8_t glyph = 0; glyph < 5; glyph++) {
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

static void draw_status(const PongGame *game, LCDRenderCache *cache)
{
    char line0[32];
    char line1[32];

    switch (game->mode) {
        case GAME_READY:
            snprintf(line0, sizeof(line0), "PONG YOU %u CPU %u",
                     game->player_score, game->cpu_score);
            snprintf(line1, sizeof(line1), "W/S OR UP/DN");
            break;
        case GAME_POINT_PAUSE:
            snprintf(line0, sizeof(line0), "YOU %u - %u CPU",
                     game->player_score, game->cpu_score);
            snprintf(line1, sizeof(line1), "POINT!");
            break;
        case GAME_OVER:
            snprintf(line0, sizeof(line0), "%s",
                     game->player_score >= WINNING_SCORE ? "YOU WIN!" : "CPU WINS!");
            snprintf(line1, sizeof(line1), "SPACE TO RESTART");
            break;
        case GAME_PLAYING:
            return;
    }

    draw_message(line0, line1);
    cache->screen_known = 0;
}

int main(void)
{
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
    reset_match(&game);
    LCDRenderCache render_cache = { 0 };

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
                } else if (event.key.keysym.sym == SDLK_w
                           || event.key.keysym.sym == SDLK_UP) {
                    game.move_up = 1;
                    if (game.mode == GAME_READY) {
                        start_game(&game);
                        last_update = SDL_GetTicks();
                        redraw = 1;
                    }
                } else if (event.key.keysym.sym == SDLK_s
                           || event.key.keysym.sym == SDLK_DOWN) {
                    game.move_down = 1;
                    if (game.mode == GAME_READY) {
                        start_game(&game);
                        last_update = SDL_GetTicks();
                        redraw = 1;
                    }
                } else if (event.key.keysym.sym == SDLK_SPACE
                           && !event.key.repeat) {
                    if (game.mode == GAME_READY) {
                               start_game(&game);
                        last_update = SDL_GetTicks();
                        redraw = 1;
                    } else if (game.mode == GAME_OVER) {
                        reset_match(&game);
                        redraw = 1;
                    }
                }
            } else if (event.type == SDL_KEYUP) {
                if (event.key.keysym.sym == SDLK_w
                    || event.key.keysym.sym == SDLK_UP) {
                    game.move_up = 0;
                } else if (event.key.keysym.sym == SDLK_s
                           || event.key.keysym.sym == SDLK_DOWN) {
                    game.move_down = 0;
                }
            } else if (event.type == SDL_WINDOWEVENT
                       && event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) {
                game.move_up = 0;
                game.move_down = 0;
            }
        }

        Uint32 now = SDL_GetTicks();
        if (game.mode == GAME_PLAYING && now - last_update >= GAME_TICK_MS) {
            last_update = now;
            update_game(&game, now);
            redraw = 1;
        } else if (game.mode == GAME_POINT_PAUSE
                   && (Sint32)(now - game.mode_until) >= 0) {
            start_ball(&game, game.serve_direction);
            last_update = now;
            redraw = 1;
        }

        if (redraw) {
            if (game.mode == GAME_PLAYING) {
                draw_playfield(&game, &render_cache);
            } else {
                draw_status(&game, &render_cache);
            }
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
