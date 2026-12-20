#include "mochi_oled.h"
#include <string.h>

#define OLED_I2C_ADDR (0x3C << 1)

static uint8_t s_oled_buf[1024];

/* Font 5x7 ASCII (0x20 ' ' .. 0x7E '~'), kolom LSB = baris atas */
static const uint8_t s_font5x7[95][5] = {
    {0x00, 0x00, 0x00, 0x00, 0x00}, /* ' ' */
    {0x00, 0x00, 0x5F, 0x00, 0x00}, /* '!' */
    {0x00, 0x07, 0x00, 0x07, 0x00}, /* '"' */
    {0x14, 0x7F, 0x14, 0x7F, 0x14}, /* '#' */
    {0x24, 0x2A, 0x7F, 0x2A, 0x12}, /* '$' */
    {0x23, 0x13, 0x08, 0x64, 0x62}, /* '%' */
    {0x36, 0x49, 0x55, 0x22, 0x50}, /* '&' */
    {0x00, 0x05, 0x03, 0x00, 0x00}, /* ''' */
    {0x00, 0x1C, 0x22, 0x41, 0x00}, /* '(' */
    {0x00, 0x41, 0x22, 0x1C, 0x00}, /* ')' */
    {0x14, 0x08, 0x3E, 0x08, 0x14}, /* '*' */
    {0x08, 0x08, 0x3E, 0x08, 0x08}, /* '+' */
    {0x00, 0x50, 0x30, 0x00, 0x00}, /* ',' */
    {0x08, 0x08, 0x08, 0x08, 0x08}, /* '-' */
    {0x00, 0x60, 0x60, 0x00, 0x00}, /* '.' */
    {0x20, 0x10, 0x08, 0x04, 0x02}, /* '/' */
    {0x3E, 0x51, 0x49, 0x45, 0x3E}, /* '0' */
    {0x00, 0x42, 0x7F, 0x40, 0x00}, /* '1' */
    {0x42, 0x61, 0x51, 0x49, 0x46}, /* '2' */
    {0x21, 0x41, 0x45, 0x4B, 0x31}, /* '3' */
    {0x18, 0x14, 0x12, 0x7F, 0x10}, /* '4' */
    {0x27, 0x45, 0x45, 0x45, 0x39}, /* '5' */
    {0x3C, 0x4A, 0x49, 0x49, 0x30}, /* '6' */
    {0x01, 0x71, 0x09, 0x05, 0x03}, /* '7' */
    {0x36, 0x49, 0x49, 0x49, 0x36}, /* '8' */
    {0x06, 0x49, 0x49, 0x29, 0x1E}, /* '9' */
    {0x00, 0x36, 0x36, 0x00, 0x00}, /* ':' */
    {0x00, 0x56, 0x36, 0x00, 0x00}, /* ';' */
    {0x08, 0x14, 0x22, 0x41, 0x00}, /* '<' */
    {0x14, 0x14, 0x14, 0x14, 0x14}, /* '=' */
    {0x00, 0x41, 0x22, 0x14, 0x08}, /* '>' */
    {0x02, 0x01, 0x51, 0x09, 0x06}, /* '?' */
    {0x32, 0x49, 0x79, 0x41, 0x3E}, /* '@' */
    {0x7E, 0x11, 0x11, 0x11, 0x7E}, /* 'A' */
    {0x7F, 0x49, 0x49, 0x49, 0x36}, /* 'B' */
    {0x3E, 0x41, 0x41, 0x41, 0x22}, /* 'C' */
    {0x7F, 0x41, 0x41, 0x22, 0x1C}, /* 'D' */
    {0x7F, 0x49, 0x49, 0x49, 0x41}, /* 'E' */
    {0x7F, 0x09, 0x09, 0x09, 0x01}, /* 'F' */
    {0x3E, 0x41, 0x49, 0x49, 0x7A}, /* 'G' */
    {0x7F, 0x08, 0x08, 0x08, 0x7F}, /* 'H' */
    {0x00, 0x41, 0x7F, 0x41, 0x00}, /* 'I' */
    {0x20, 0x40, 0x41, 0x3F, 0x01}, /* 'J' */
    {0x7F, 0x08, 0x14, 0x22, 0x41}, /* 'K' */
    {0x7F, 0x40, 0x40, 0x40, 0x40}, /* 'L' */
    {0x7F, 0x02, 0x0C, 0x02, 0x7F}, /* 'M' */
    {0x7F, 0x04, 0x08, 0x10, 0x7F}, /* 'N' */
    {0x3E, 0x41, 0x41, 0x41, 0x3E}, /* 'O' */
    {0x7F, 0x09, 0x09, 0x09, 0x06}, /* 'P' */
    {0x3E, 0x41, 0x51, 0x21, 0x5E}, /* 'Q' */
    {0x7F, 0x09, 0x19, 0x29, 0x46}, /* 'R' */
    {0x46, 0x49, 0x49, 0x49, 0x31}, /* 'S' */
    {0x01, 0x01, 0x7F, 0x01, 0x01}, /* 'T' */
    {0x3F, 0x40, 0x40, 0x40, 0x3F}, /* 'U' */
    {0x1F, 0x20, 0x40, 0x20, 0x1F}, /* 'V' */
    {0x3F, 0x40, 0x38, 0x40, 0x3F}, /* 'W' */
    {0x63, 0x14, 0x08, 0x14, 0x63}, /* 'X' */
    {0x07, 0x08, 0x70, 0x08, 0x07}, /* 'Y' */
    {0x61, 0x51, 0x49, 0x45, 0x43}, /* 'Z' */
    {0x00, 0x7F, 0x41, 0x41, 0x00}, /* '[' */
    {0x02, 0x04, 0x08, 0x10, 0x20}, /* '\' */
    {0x00, 0x41, 0x41, 0x7F, 0x00}, /* ']' */
    {0x04, 0x02, 0x01, 0x02, 0x04}, /* '^' */
    {0x40, 0x40, 0x40, 0x40, 0x40}, /* '_' */
    {0x00, 0x01, 0x02, 0x04, 0x00}, /* '`' */
    {0x20, 0x54, 0x54, 0x54, 0x78}, /* 'a' */
    {0x7F, 0x48, 0x44, 0x44, 0x38}, /* 'b' */
    {0x38, 0x44, 0x44, 0x44, 0x20}, /* 'c' */
    {0x38, 0x44, 0x44, 0x48, 0x7F}, /* 'd' */
    {0x38, 0x54, 0x54, 0x54, 0x18}, /* 'e' */
    {0x08, 0x7E, 0x09, 0x01, 0x02}, /* 'f' */
    {0x0C, 0x52, 0x52, 0x52, 0x3E}, /* 'g' */
    {0x7F, 0x08, 0x04, 0x04, 0x78}, /* 'h' */
    {0x00, 0x44, 0x7D, 0x40, 0x00}, /* 'i' */
    {0x20, 0x40, 0x44, 0x3D, 0x00}, /* 'j' */
    {0x7F, 0x10, 0x28, 0x44, 0x00}, /* 'k' */
    {0x00, 0x41, 0x7F, 0x40, 0x00}, /* 'l' */
    {0x7C, 0x04, 0x18, 0x04, 0x78}, /* 'm' */
    {0x7C, 0x08, 0x04, 0x04, 0x78}, /* 'n' */
    {0x38, 0x44, 0x44, 0x44, 0x38}, /* 'o' */
    {0x7C, 0x14, 0x14, 0x14, 0x08}, /* 'p' */
    {0x08, 0x14, 0x14, 0x18, 0x7C}, /* 'q' */
    {0x7C, 0x08, 0x04, 0x04, 0x08}, /* 'r' */
    {0x48, 0x54, 0x54, 0x54, 0x20}, /* 's' */
    {0x04, 0x3F, 0x44, 0x40, 0x20}, /* 't' */
    {0x3C, 0x40, 0x40, 0x20, 0x7C}, /* 'u' */
    {0x1C, 0x20, 0x40, 0x20, 0x1C}, /* 'v' */
    {0x3C, 0x40, 0x30, 0x40, 0x3C}, /* 'w' */
    {0x44, 0x28, 0x10, 0x28, 0x44}, /* 'x' */
    {0x0C, 0x50, 0x50, 0x50, 0x3C}, /* 'y' */
    {0x44, 0x64, 0x54, 0x4C, 0x44}, /* 'z' */
    {0x00, 0x08, 0x36, 0x41, 0x00}, /* '{' */
    {0x00, 0x00, 0x7F, 0x00, 0x00}, /* '|' */
    {0x00, 0x41, 0x36, 0x08, 0x00}, /* '}' */
    {0x10, 0x08, 0x08, 0x10, 0x08}  /* '~' */
};

static void oled_write_cmd(I2C_HandleTypeDef *hi2c, uint8_t cmd)
{
    uint8_t data[2] = {0x00, cmd};
    HAL_I2C_Master_Transmit(hi2c, OLED_I2C_ADDR, data, 2, 10);
}

void MochiOLED_Init(I2C_HandleTypeDef *hi2c)
{
    HAL_Delay(50);
    const uint8_t init_cmds[] = {
        0xAE, 0x20, 0x02, 0xB0, 0xC8, 0x00, 0x10, 0x40,
        0x81, 0xCF, 0xA1, 0xA6, 0xA8, 0x3F, 0xA4, 0xD3,
        0x00, 0xD5, 0x80, 0xD9, 0xF1, 0xDA, 0x12, 0xDB,
        0x40, 0x8D, 0x14, 0xAF
    };
    for (uint8_t i = 0; i < sizeof(init_cmds); i++) {
        oled_write_cmd(hi2c, init_cmds[i]);
    }
    MochiOLED_Clear();
    MochiOLED_Update(hi2c);
}

void MochiOLED_Clear(void)
{
    memset(s_oled_buf, 0, sizeof(s_oled_buf));
}

void MochiOLED_Update(I2C_HandleTypeDef *hi2c)
{
    for (uint8_t page = 0; page < 8; page++) {
        oled_write_cmd(hi2c, (uint8_t)(0xB0 + page));
        oled_write_cmd(hi2c, 0x00);
        oled_write_cmd(hi2c, 0x10);
        uint8_t pkt[129];
        pkt[0] = 0x40;
        memcpy(&pkt[1], &s_oled_buf[page * 128], 128);
        HAL_I2C_Master_Transmit(hi2c, OLED_I2C_ADDR, pkt, 129, 20);
    }
}

void MochiOLED_DrawPixel(int x, int y, uint8_t on)
{
    if (x < 0 || x >= 128 || y < 0 || y >= 64) {
        return;
    }
    if (on) {
        s_oled_buf[x + (y / 8) * 128] |= (uint8_t)(1U << (y % 8));
    } else {
        s_oled_buf[x + (y / 8) * 128] &= (uint8_t)~(1U << (y % 8));
    }
}

void MochiOLED_DrawHLine(int x, int y, int w, uint8_t on)
{
    for (int i = 0; i < w; i++) {
        MochiOLED_DrawPixel(x + i, y, on);
    }
}

void MochiOLED_DrawVLine(int x, int y, int h, uint8_t on)
{
    for (int i = 0; i < h; i++) {
        MochiOLED_DrawPixel(x, y + i, on);
    }
}

void MochiOLED_FillRoundRect(int x0, int y0, int w, int h, int r, uint8_t on)
{
    for (int y = y0; y < y0 + h; y++) {
        for (int x = x0; x < x0 + w; x++) {
            int dx = (x < x0 + r) ? (x0 + r - x) : (x >= x0 + w - r) ? (x - (x0 + w - r - 1)) : 0;
            int dy = (y < y0 + r) ? (y0 + r - y) : (y >= y0 + h - r) ? (y - (y0 + h - r - 1)) : 0;
            if (dx * dx + dy * dy <= r * r) {
                MochiOLED_DrawPixel(x, y, on);
            }
        }
    }
}

void MochiOLED_DrawRoundRect(int x0, int y0, int w, int h, int r, uint8_t on)
{
    MochiOLED_DrawHLine(x0 + r, y0, w - 2 * r, on);
    MochiOLED_DrawHLine(x0 + r, y0 + h - 1, w - 2 * r, on);
    MochiOLED_DrawVLine(x0, y0 + r, h - 2 * r, on);
    MochiOLED_DrawVLine(x0 + w - 1, y0 + r, h - 2 * r, on);
    for (int dy = 0; dy <= r; dy++) {
        for (int dx = 0; dx <= r; dx++) {
            int d2 = dx * dx + dy * dy;
            if (d2 >= (r - 1) * (r - 1) && d2 <= r * r) {
                MochiOLED_DrawPixel(x0 + r - dx, y0 + r - dy, on);
                MochiOLED_DrawPixel(x0 + w - 1 - r + dx, y0 + r - dy, on);
                MochiOLED_DrawPixel(x0 + r - dx, y0 + h - 1 - r + dy, on);
                MochiOLED_DrawPixel(x0 + w - 1 - r + dx, y0 + h - 1 - r + dy, on);
            }
        }
    }
}

void MochiOLED_DrawChar(int x, int y, char c, uint8_t on, uint8_t scale)
{
    if (c < 0x20 || c > 0x7E) {
        c = '?';
    }
    const uint8_t *glyph = s_font5x7[c - 0x20];
    for (int col = 0; col < 5; col++) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; row++) {
            if (bits & (1U << row)) {
                for (uint8_t sy = 0; sy < scale; sy++) {
                    for (uint8_t sx = 0; sx < scale; sx++) {
                        MochiOLED_DrawPixel(x + col * scale + sx, y + row * scale + sy, on);
                    }
                }
            }
        }
    }
}

void MochiOLED_DrawString(int x, int y, const char *str, uint8_t on, uint8_t scale)
{
    if (str == NULL) {
        return;
    }
    int cur_x = x;
    while (*str) {
        if (cur_x + 5 * scale > 127) {
            break;
        }
        MochiOLED_DrawChar(cur_x, y, *str, on, scale);
        cur_x += 6 * scale;
        str++;
    }
}

static void draw_arc_eye(int cx, int cy, int w, int h, int thickness, uint8_t upward)
{
    int half = w / 2;
    if (half <= 0) {
        return;
    }
    for (int dx = -half; dx <= half; dx++) {
        int y_off = (dx * dx * h) / (half * half);
        int base_y = upward ? (cy - h + y_off) : (cy + h - y_off - thickness);
        for (int t = 0; t < thickness; t++) {
            MochiOLED_DrawPixel(cx + dx, base_y + t, 1);
        }
    }
}

static void draw_blush(int lx, int rx, int y)
{
    /* Garis pipi minimalis imut (2 garis pendek per sisi) */
    for (int i = 0; i < 2; i++) {
        MochiOLED_DrawPixel(lx + i * 4, y + 1, 1);
        MochiOLED_DrawPixel(lx + i * 4 + 1, y, 1);

        MochiOLED_DrawPixel(rx + i * 4, y + 1, 1);
        MochiOLED_DrawPixel(rx + i * 4 + 1, y, 1);
    }
}

static void draw_sparkle(int cx, int cy, int r)
{
    MochiOLED_DrawHLine(cx - r, cy, 2 * r + 1, 1);
    MochiOLED_DrawVLine(cx, cy - r, 2 * r + 1, 1);
}

static void draw_mouth(int cx, int y, uint8_t kind)
{
    if (kind == 1U) {
        /* Senyum mungil 'u' */
        MochiOLED_DrawHLine(cx - 2, y + 2, 5, 1);
        MochiOLED_DrawPixel(cx - 3, y + 1, 1);
        MochiOLED_DrawPixel(cx + 3, y + 1, 1);
    } else if (kind == 2U) {
        /* Mulut mungil 'o' ingin tahu */
        MochiOLED_DrawRoundRect(cx - 2, y, 5, 5, 1, 1);
    } else if (kind == 3U) {
        /* Mulut mungil 'w' menggemaskan */
        MochiOLED_DrawPixel(cx - 4, y, 1);
        MochiOLED_DrawPixel(cx - 3, y + 1, 1);
        MochiOLED_DrawPixel(cx - 2, y + 1, 1);
        MochiOLED_DrawPixel(cx - 1, y, 1);
        MochiOLED_DrawPixel(cx, y, 1);
        MochiOLED_DrawPixel(cx + 1, y + 1, 1);
        MochiOLED_DrawPixel(cx + 2, y + 1, 1);
        MochiOLED_DrawPixel(cx + 3, y, 1);
    }
}

static void draw_eyes(
    MochiFace_t face,
    int center_y,
    int compact,
    int8_t eye_dx,
    int8_t eye_dy,
    uint8_t anim_frame
)
{
    int eye_w = compact ? 24 : 30;
    int left_x = (compact ? 28 : 24) + eye_dx;
    int right_x = (compact ? 76 : 74) + eye_dx;
    int cy = center_y + eye_dy;
    int mouth_x = 64 + (eye_dx / 2);
    int mouth_y = cy + 17;

    switch (face) {
    case MOCHI_FACE_BLINK: {
        int h = 3;
        MochiOLED_FillRoundRect(left_x, cy - h / 2, eye_w, h, 1, 1);
        MochiOLED_FillRoundRect(right_x, cy - h / 2, eye_w, h, 1, 1);
        break;
    }
    case MOCHI_FACE_WINK: {
        int h = compact ? 18 : 26;
        int r = compact ? 6 : 8;
        MochiOLED_FillRoundRect(left_x, cy - h / 2, eye_w, h, r, 1);
        draw_arc_eye(right_x + eye_w / 2, cy + 4, eye_w - 2, compact ? 7 : 9, 3, 1);
        draw_blush(left_x - 6, right_x + eye_w, cy + (compact ? 7 : 12));
        if (!compact) {
            draw_mouth(mouth_x, mouth_y, 1U);
        }
        break;
    }
    case MOCHI_FACE_HAPPY: {
        int bounce = (anim_frame & 1U) ? -1 : 0;
        draw_arc_eye(left_x + eye_w / 2, cy + 4 + bounce, eye_w - 2, compact ? 7 : 10, 3, 1);
        draw_arc_eye(right_x + eye_w / 2, cy + 4 + bounce, eye_w - 2, compact ? 7 : 10, 3, 1);
        draw_blush(left_x - 6, right_x + eye_w, cy + (compact ? 7 : 12));
        if (!compact) {
            draw_mouth(mouth_x, mouth_y + bounce, 3U);
        }
        break;
    }
    case MOCHI_FACE_EXCITED: {
        int bounce = (anim_frame & 1U) ? -1 : 0;
        int h = compact ? 20 : 28;
        int r = compact ? 7 : 9;
        MochiOLED_FillRoundRect(left_x, cy - h / 2 + bounce, eye_w, h, r, 1);
        MochiOLED_FillRoundRect(right_x, cy - h / 2 + bounce, eye_w, h, r, 1);
        /* Kilau tunggal minimalis agar tetap bersih */
        MochiOLED_FillRoundRect(left_x + 5, cy - h / 2 + 4 + bounce, 4, 4, 1, 0);
        MochiOLED_FillRoundRect(right_x + 5, cy - h / 2 + 4 + bounce, 4, 4, 1, 0);
        draw_blush(left_x - 6, right_x + eye_w, cy + (compact ? 8 : 14));
        if (!compact) {
            draw_mouth(mouth_x, mouth_y + 1 + bounce, 3U);
            if (anim_frame & 1U) {
                draw_sparkle(left_x - 9, cy - 11, 2);
                draw_sparkle(right_x + eye_w + 8, cy - 9, 2);
            } else {
                draw_sparkle(left_x - 8, cy - 9, 1);
                draw_sparkle(right_x + eye_w + 9, cy - 11, 1);
            }
        }
        break;
    }
    case MOCHI_FACE_SLEEPY: {
        int breathe = (anim_frame & 1U) ? 1 : 0;
        int h = (compact ? 5 : 6) + breathe;
        MochiOLED_FillRoundRect(left_x, cy + 1, eye_w, h, 2, 1);
        MochiOLED_FillRoundRect(right_x, cy + 1, eye_w, h, 2, 1);
        if (!compact) {
            int zy = 14 - (int)(anim_frame % 4U);
            MochiOLED_DrawChar(109, zy + 4, 'z', 1, 1);
            if (anim_frame & 1U) {
                MochiOLED_DrawChar(117, zy, 'Z', 1, 1);
            }
        }
        break;
    }
    case MOCHI_FACE_FOCUS: {
        int h = compact ? 10 : 12;
        MochiOLED_FillRoundRect(left_x, cy - h / 2, eye_w, h, 4, 1);
        MochiOLED_FillRoundRect(right_x, cy - h / 2, eye_w, h, 4, 1);
        break;
    }
    case MOCHI_FACE_LISTEN: {
        int pulse = (anim_frame & 1U) ? 2 : 0;
        int h = (compact ? 18 : 25) + pulse;
        int r = compact ? 6 : 8;
        MochiOLED_FillRoundRect(left_x, cy - h / 2, eye_w, h, r, 1);
        MochiOLED_FillRoundRect(right_x, cy - h / 2, eye_w, h, r, 1);
        if (!compact) {
            draw_mouth(mouth_x, mouth_y + 1, 2U);
        }
        break;
    }
    case MOCHI_FACE_ALARM: {
        int h = compact ? 20 : 26;
        int r = compact ? 6 : 8;
        if (anim_frame & 1U) {
            MochiOLED_DrawRoundRect(left_x, cy - h / 2, eye_w, h, r, 1);
            MochiOLED_DrawRoundRect(right_x, cy - h / 2, eye_w, h, r, 1);
        } else {
            MochiOLED_FillRoundRect(left_x, cy - h / 2, eye_w, h, r, 1);
            MochiOLED_FillRoundRect(right_x, cy - h / 2, eye_w, h, r, 1);
        }
        if (!compact && (anim_frame & 1U)) {
            draw_mouth(mouth_x, mouth_y, 2U);
        }
        break;
    }
    case MOCHI_FACE_CURIOUS: {
        int lh = compact ? 18 : 26;
        int rh = compact ? 12 : 17;
        int lr = compact ? 6 : 8;
        int rr = compact ? 4 : 6;
        if (eye_dx >= 0) {
            MochiOLED_FillRoundRect(left_x, cy - lh / 2, eye_w, lh, lr, 1);
            MochiOLED_FillRoundRect(right_x, cy - rh / 2 + 2, eye_w, rh, rr, 1);
        } else {
            MochiOLED_FillRoundRect(left_x, cy - rh / 2 + 2, eye_w, rh, rr, 1);
            MochiOLED_FillRoundRect(right_x, cy - lh / 2, eye_w, lh, lr, 1);
        }
        if (!compact) {
            draw_mouth(mouth_x, mouth_y, 2U);
        }
        break;
    }
    case MOCHI_FACE_COZY: {
        int sway = (anim_frame & 1U) ? 1 : 0;
        draw_arc_eye(left_x + eye_w / 2, cy - 3 + sway, eye_w - 4, compact ? 5 : 7, 3, 0);
        draw_arc_eye(right_x + eye_w / 2, cy - 3 + sway, eye_w - 4, compact ? 5 : 7, 3, 0);
        draw_blush(left_x - 6, right_x + eye_w, cy + (compact ? 6 : 11));
        if (!compact) {
            draw_mouth(mouth_x, mouth_y - 1 + sway, 3U);
        }
        break;
    }
    case MOCHI_FACE_NORMAL:
    default: {
        int h = compact ? 18 : 26;
        int r = compact ? 6 : 8;
        MochiOLED_FillRoundRect(left_x, cy - h / 2, eye_w, h, r, 1);
        MochiOLED_FillRoundRect(right_x, cy - h / 2, eye_w, h, r, 1);
        break;
    }
    }
}

void MochiOLED_RenderSceneEx(
    I2C_HandleTypeDef *hi2c,
    MochiFace_t face,
    int8_t eye_dx,
    int8_t eye_dy,
    uint8_t anim_frame,
    uint8_t mic_level_pct,
    const char *status_left,
    const char *status_right,
    const char *bubble_line1,
    const char *bubble_line2
)
{
    MochiOLED_Clear();

    /* Status bar paling atas (y = 0..7) */
    if (status_left && status_left[0] != '\0') {
        MochiOLED_DrawString(2, 0, status_left, 1, 1);
    }
    if (status_right && status_right[0] != '\0') {
        int len = (int)strlen(status_right);
        int rx = 126 - len * 6;
        if (rx < 44) {
            rx = 44;
        }
        MochiOLED_DrawString(rx, 0, status_right, 1, 1);
    }

    int has_bubble = (bubble_line1 && bubble_line1[0] != '\0');
    if (has_bubble) {
        draw_eyes(face, 22, 1, eye_dx, eye_dy, anim_frame);
        MochiOLED_DrawRoundRect(0, 38, 128, 26, 4, 1);
        MochiOLED_DrawPixel(62, 37, 1);
        MochiOLED_DrawPixel(65, 37, 1);
        MochiOLED_DrawHLine(63, 38, 2, 0);

        if (mic_level_pct > 0) {
            /* Bar level audio real-time di baris bawah bubble saat mendengarkan */
            MochiOLED_DrawString(5, 42, bubble_line1, 1, 1);
            int bar_max = 114;
            int bar_w = (int)mic_level_pct * bar_max / 100;
            if (bar_w > bar_max) bar_w = bar_max;
            MochiOLED_DrawRoundRect(6, 53, 116, 7, 1, 1);
            if (bar_w > 0) {
                MochiOLED_FillRoundRect(7, 54, bar_w, 5, 0, 1);
            }
        } else if (bubble_line2 && bubble_line2[0] != '\0') {
            MochiOLED_DrawString(5, 42, bubble_line1, 1, 1);
            MochiOLED_DrawString(5, 53, bubble_line2, 1, 1);
        } else {
            MochiOLED_DrawString(5, 47, bubble_line1, 1, 1);
        }
    } else {
        draw_eyes(face, 33, 0, eye_dx, eye_dy, anim_frame);
    }

    MochiOLED_Update(hi2c);
}

void MochiOLED_RenderScene(
    I2C_HandleTypeDef *hi2c,
    MochiFace_t face,
    const char *status_left,
    const char *status_right,
    const char *bubble_line1,
    const char *bubble_line2
)
{
    MochiOLED_RenderSceneEx(hi2c, face, 0, 0, 0, 0, status_left, status_right, bubble_line1, bubble_line2);
}
