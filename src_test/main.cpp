/**
 * LCD MODE SWITCH TEST
 * Pins: Button1=4, Button2=5, Button3=6 (Active HIGH, 3.3V soldered)
 * LCD I2C 0x27 16x2
 *
 * Mode 1: Love letter to Agnes Paramitha Gosali (running text)
 * Mode 2: Pixelated cat dance (2-char wide sprite, based on CatGenerator proportions)
 * Mode 3: I love u bubu <3 (running text)
 *
 * Cat sprite: 10x8px (2x LCD custom chars), scaled from CatGenerator 32x32 grid
 *   Ears  : (9,5) 4x4 each  -> top-corner pixels
 *   Head  : (9,9) 14x8      -> full width rows 2-5
 *   Eyes  : 2x2 at x=12,18  -> unlit holes at col 2 and col 7
 *   Body  : (11,17) 10x10   -> rows 6-7, narrower
 */

#include <Arduino.h>
#include <LiquidCrystal_I2C.h>

#define BTN1 4
#define BTN2 5
#define BTN3 6

#define DEBOUNCE_MS   150UL
#define CONFIRM_COUNT 15
#define SCROLL_SPEED  300UL

LiquidCrystal_I2C lcd(0x27, 16, 2);

uint8_t currentMode = 0;
uint8_t conf[3] = {0, 0, 0};
unsigned long lastTrigger = 0;
unsigned long lastScroll = 0;
int scrollPos = 0;

// Cat dance state
uint8_t catFrame = 0;
int catPos = 0;
int catDir = 1;

// ----- Cat sprite pixel data (scaled from CatGenerator 32x32) -----
//
//  10 cols wide (left 5 | right 5), 8 rows tall
//  Lit=1 (filled), Unlit=0 (hollow/eye)
//
//  Col:  0 1 2 3 4 | 5 6 7 8 9
//  Row0: . # . . . | . . . # .   <- ear tips (pointy, from ex1=9 ex2=19)
//  Row1: # # # . . | . . # # #   <- ear base (4px each)
//  Row2: # # # # # | # # # # #   <- head top (hx=9 hw=14)
//  Row3: # # . # # | # # . # #   <- eyes open (2x2 holes at x=12,18)
//  Row4: # # # # # | # # # # #   <- mid face
//  Row5: # # # # # | # # # # #   <- lower face
//  Row6: . # # # # | # # # # .   <- body (bx=11 bw=10, narrower than head)
//  Row7: . # . # . | . # . # .   <- paws (px=11, 3px each)

// Frame 1: normal, eyes open
byte catLF1[8] = {
    0b01000,   // Row0: . # . . .
    0b11100,   // Row1: # # # . .
    0b11111,   // Row2: # # # # #
    0b11011,   // Row3: # # . # #   <- left eye hole at bit2
    0b11111,   // Row4: # # # # #
    0b11111,   // Row5: # # # # #
    0b01111,   // Row6: . # # # #
    0b01010    // Row7: . # . # .
};

byte catRF1[8] = {
    0b00010,   // Row0: . . . # .
    0b00111,   // Row1: . . # # #
    0b11111,   // Row2: # # # # #
    0b11011,   // Row3: # # . # #   <- right eye hole at bit2
    0b11111,   // Row4: # # # # #
    0b11111,   // Row5: # # # # #
    0b11110,   // Row6: # # # # .
    0b01010    // Row7: . # . # .
};

// Frame 2: dancing, eyes squinting (happy), paws shifted
//  Row3: filled (squint) instead of hole
//  Row7: paws alternated . . # . # | # . # . .
byte catLF2[8] = {
    0b01000,   // Row0: . # . . .
    0b11100,   // Row1: # # # . .
    0b11111,   // Row2: # # # # #
    0b11111,   // Row3: # # # # #   <- eyes squinting (filled=happy)
    0b11111,   // Row4: # # # # #
    0b11101,   // Row5: # # # . #   <- mouth curl left
    0b01111,   // Row6: . # # # #
    0b00101    // Row7: . . # . #   <- paw shift
};

byte catRF2[8] = {
    0b00010,   // Row0: . . . # .
    0b00111,   // Row1: . . # # #
    0b11111,   // Row2: # # # # #
    0b11111,   // Row3: # # # # #   <- eyes squinting
    0b11111,   // Row4: # # # # #
    0b10111,   // Row5: # . # # #   <- mouth curl right
    0b11110,   // Row6: # # # # .
    0b10100    // Row7: # . # . .   <- paw shift
};

// ----------------------------------------------------------------

const char msg1[] =
    "   Dear Agnes Paramitha Gosali... Happy Anniversaryy, I hope there will "
    "be the 2nd 3rd 4th and infinity anniversary for us";
const char msg3[] = "   I love u bubu <3   ";

const char *getCurrentMsg() {
    if (currentMode == 1) return msg1;
    if (currentMode == 3) return msg3;
    return nullptr;
}

void showRow0() {
    lcd.setCursor(0, 0);
    if (currentMode == 0) {
        lcd.print("  SmartValve v2 ");
    } else {
        lcd.print("-- Mode ");
        lcd.print(currentMode);
        lcd.print(" -------");
    }
}

void scrollRow1() {
    const char *msg = getCurrentMsg();
    if (!msg) {
        lcd.setCursor(0, 1);
        lcd.print("  Press a button");
        return;
    }

    int len = (int)strlen(msg);
    lcd.setCursor(0, 1);
    for (uint8_t i = 0; i < 16; i++) {
        int idx = (scrollPos + i) % len;
        lcd.print(msg[idx]);
    }

    scrollPos++;
    if (scrollPos >= len) scrollPos = 0;
}

void showCatDance() {
    // Slot 0/1 = frame 1 (L/R), slot 2/3 = frame 2 (L/R)
    uint8_t L = (catFrame == 0) ? 0 : 2;
    uint8_t R = (catFrame == 0) ? 1 : 3;

    // Row 0: cat sprite bouncing across display
    lcd.setCursor(0, 0);
    for (uint8_t i = 0; i < 16; i++) {
        if      (i == (uint8_t)catPos)     lcd.write(byte(L));
        else if (i == (uint8_t)(catPos+1)) lcd.write(byte(R));
        else                               lcd.print(' ');
    }

    // Row 1: flavor text
    lcd.setCursor(0, 1);
    lcd.print("~~ nyaa  nyaa ~~");

    // Advance animation state
    catFrame = (catFrame == 0) ? 1 : 0;
    catPos   += catDir;
    if (catPos >= 14) catDir = -1;
    if (catPos <= 0)  catDir =  1;
}

void setup() {
    pinMode(BTN1, INPUT);
    pinMode(BTN2, INPUT);
    pinMode(BTN3, INPUT);

    lcd.init();
    lcd.backlight();
    lcd.clear();

    // Pre-load all 4 cat char slots — no createChar() during animation
    lcd.createChar(0, catLF1);
    lcd.createChar(1, catRF1);
    lcd.createChar(2, catLF2);
    lcd.createChar(3, catRF2);

    showRow0();
    lcd.setCursor(0, 1);
    lcd.print("  Press a button");
}

void loop() {
    bool btn[3] = {
        digitalRead(BTN1) == HIGH,
        digitalRead(BTN2) == HIGH,
        digitalRead(BTN3) == HIGH
    };

    unsigned long now = millis();

    for (uint8_t i = 0; i < 3; i++) {
        if (btn[i]) {
            if (conf[i] < CONFIRM_COUNT) conf[i]++;
        } else {
            conf[i] = 0;
        }

        if (conf[i] >= CONFIRM_COUNT && (now - lastTrigger) > DEBOUNCE_MS) {
            uint8_t newMode = i + 1;
            if (currentMode != newMode) {
                currentMode = newMode;
                scrollPos = 0;
                catPos    = 0;
                catDir    = 1;
                catFrame  = 0;
                lcd.clear();
            }
            lastTrigger = now;
            for (uint8_t j = 0; j < 3; j++) if (j != i) conf[j] = 0;
        }
    }

    if (currentMode != 0 && (now - lastScroll) >= SCROLL_SPEED) {
        lastScroll = now;
        if (currentMode == 2) {
            showCatDance();
        } else {
            showRow0();
            scrollRow1();
        }
    }

    delay(10);
}
