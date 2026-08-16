//  Copyright 2026      by Steve Clark

//  This software is provided 'as-is', without any express or implied
//  warranty.  In no event will the authors be held liable for any damages
//  arising from the use of this software.

//  Permission is granted to anyone to use this software for any purpose,
//  including commercial applications, and to alter it and redistribute it
//  freely, subject to the following restrictions:

//  1. The origin of this software must not be misrepresented; you must not
//     claim that you wrote the original software. If you use this software
//     in a product, an acknowledgment in the product documentation would be
//     appreciated but is not required. 
//  2. Altered source versions must be plainly marked as such, and must not be
//     misrepresented as being the original software.
//  3. This notice may not be removed or altered from any source distribution.

#include "common.h"

#include "cpu.h"
#include "mem.h"
#include "ula.h"
#include "psg.h"
#include "bus.h"

#include "spectrum.h"

// timer -----------------------------------------------------------------------
typedef struct
{
    int     acc;
    int     rate;
    int     remainder;
    int     divisor;
}
TIMER;

static TIMER    timerAudio =
{
    .acc = 0, .rate = 0, .remainder = SAMPLERATE, .divisor = 6988800
};
static TIMER    timerTape =
{
    .acc = 0, .rate = 0, .remainder = SECOND, .divisor = 6988800
};

// video -----------------------------------------------------------------------
static const BYTE   tvColour[2] = {0x00, 0xff};
static const BYTE   tvBright[2] = {0xa0, 0xff};

static int          tvTopLine = 0;

// audio -----------------------------------------------------------------------
#define BUFFERSIZE      4095
#define BUFFER(b, c)    b.buffer[(b.c) & BUFFERSIZE]

#define LEFT            0
#define RIGHT           1

typedef struct
{
    short       buffer[BUFFERSIZE + 1];
    WORD        read;
    WORD        write;
}
BUFFER;

static BUFFER           audioOutput, audioInput;

static short            silence = 0; // constant
static short            *audioMap[2][3] = {{&PSG_A, &PSG_B, &PSG_C}, {&PSG_A, &PSG_B, &PSG_C}};

// keyboard --------------------------------------------------------------------
typedef struct
{
    int     row;
    int     bit;
}
MAP;

static const MAP    keyMap[40] =
{
    {4, 0}, {3, 0}, {3, 1}, {3, 2}, {3, 3}, {3, 4}, {4, 4}, {4, 3}, {4, 2}, {4, 1},
    {1, 0}, {7, 4}, {0, 3}, {1, 2}, {2, 2}, {1, 3}, {1, 4}, {6, 4}, {5, 2}, {6, 3},
    {6, 2}, {6, 1}, {7, 2}, {7, 3}, {5, 1}, {5, 0}, {2, 0}, {2, 3}, {1, 1}, {2, 4},
    {5, 3}, {0, 4}, {2, 1}, {0, 2}, {5, 4}, {0, 1}, {0, 0}, {7, 1}, {7, 0}, {6, 0}
};

static BYTE         keyRow[8] = {0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f, 0x1f};

static BYTE         discard; // unwanted key data
static BYTE         *keyData[2] = {&ulaKeyData, &discard};

// joystick --------------------------------------------------------------------
static int      joyMap[2][6] =
{
    {KEY_P, KEY_O, KEY_A, KEY_Q, KEY_SP, 40},
    {KEY_8, KEY_5, KEY_6, KEY_7, KEY_0,  40}
};

static int      joyData[40][2] =
{
    {1, 4}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {1, 1}, {1, 2}, {1, 3}, {1, 0}, {0, 5},
    {0, 2}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5},
    {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 1}, {0, 0}, {0, 3}, {0, 5}, {0, 5}, {0, 5},
    {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 5}, {0, 4}, {0, 5}
};

void (*SPECTRUM_Joystick)(int, int, int) = Sinclair_Input;

// expansion bus ---------------------------------------------------------------
short       busPin[56] =
{
    [BUSPIN_RESET - 1] = HIGH, [BUSPIN_ROMCS - 1] = HIGH
};
WORD        busAddress;
BYTE        busDataOut, busDataIn;
int         busState;

// timer -----------------------------------------------------------------------
static void Timer_Set(TIMER *timer, int numerator, int divisor)
{
    timer->acc = 0;
    timer->rate = numerator / divisor;
    timer->remainder = numerator - timer->rate * divisor;
    timer->divisor = divisor;
}

static int Timer_Update(TIMER *timer)
{
    timer->acc += timer->remainder;
    if (timer->acc < timer->divisor)
    {
        return timer->rate;
    }

    timer->acc -= timer->divisor;

    return timer->rate + 1;
}

// spectrum --------------------------------------------------------------------
void SPECTRUM_TVScan(BYTE *screen)
{
    static int      samples = 0;
    static int      count = 0;
    static short    tape = 0;

    int             column = 0;

    screen += tvTopLine;

    do
    {
        ULA_VB = MMU_Q3;
        ULA_RD = CPU_RD;
        ULA_WR = CPU_WR;
        ULA_IORQ = CPU_IORQ | CPU_A0;
        ULA_A14 = HAL_ULA14;
        ULA_A15 = HAL_ULA15;
        ULA_MREQ = CPU_MREQ;
        ULA_Cycle();

        // contended memory
        MEM_WE = ULA_DRAMWE;
        MEM_RAS = ULA_RAS;
        MEM_CAS = ULA_CAS;
        if (ulaAddState == LOW) // ula has priority of contended memory
        {
            memAddress[1] = ulaAddress;
        }
        else if (ULA_RAS == LOW) // this allows the floating bus to work
        {
            // both HAL_VA15 and HAL_VA14 go via IC30
            memAddress[1] = (HAL_VA15 << 15) | (HAL_VA14 << 14) | pcfAddressOut[1];
            memDataIn = cpuData;
        }
        MEM_Cycle(1);
        if (ulaAddState == LOW && memState[1] == LOW)
        {
            ulaDataIn = memDataOut[1];
        }
        else
        {
            ulaDataIn = cpuData;
        }

        CPU_CLK = ULA_PHICPU;
        CPU_INT = ULA_INT;
        CPU_RESET = BUS_RESET;
        MMU_CLR = BUS_RESET;
        if (CPU_CLK == LOW || BUS_RESET == LOW)
        {
            // io reading

            // expansion bus first ...
            BUS_A15 = CPU_A15;
            BUS_MREQ = CPU_MREQ;
            BUS_IORQ = CPU_IORQ;
            BUS_RD = CPU_RD;
            BUS_WR = CPU_WR;
            BUS_M1 = CPU_M1;
            BUS_A14 = CPU_A14;
            BUS_A12 = CPU_A12;
            BUS_A0 = CPU_A0;
            BUS_A1 = CPU_A1;
            BUS_A7 = CPU_A7;
            BUS_A6 = CPU_A6;
            BUS_A5 = CPU_A5;
            BUS_A11 = CPU_A11;
            busAddress = cpuAddress;
            busDataOut = 0xff;
            busDataIn = cpuData;
            busState = HIGH;
            Sinclair_Read();
            Cursor_Read();
            Kempston_Read();
            Fuller_Read();
            TAPE_Cycle();

            if (psgState == LOW || ulaState == LOW || busState == LOW)
            {
                cpuData = psgDataOut & ulaDataOut & busDataOut;
            }
            else if (CPU_IORQ == LOW) // no response
            {
                if (CPU_RD == LOW && memState[1] == LOW)
                {
                    cpuData = memDataOut[1];
                }
                else if (CPU_M1 == LOW)
                {
                    cpuData = busDataOut;
                }
            }

            // memory
            ROM_CE = ULA_ROMS | (!BUS_ROMCS);
            ROM_OE = CPU_MREQ;
            ROM_A14 = MMU_Q4;
            romAddress = cpuAddress & 0x3fff;
            ROM_Cycle();

            MEM_WE = CPU_WR;
            MEM_RAS = CPU_MREQ;
            MEM_CAS = PCF_CAS;
            memAddress[0] = pcfAddressOut[0];
            memDataIn = cpuData;
            MEM_Cycle(0);

            if (romState == LOW || memState[0] == LOW)
            {
                cpuData = romData & memDataOut[0];
            }
            else if (CPU_MREQ == LOW && ulaAddState == HIGH && memState[1] == LOW)
            {
                cpuData = memDataOut[1];
            }

            CPU_Cycle();

            // decoding ...
            HAL_A15 = CPU_A15;
            HAL_A14 = CPU_A14;
            HAL_A1 = CPU_A1;
            HAL_IORQ = CPU_IORQ;
            HAL_B0 = MMU_Q0;
            HAL_B1 = MMU_Q1;
            HAL_B2 = MMU_Q2;
            HAL_RD = CPU_RD;
            HAL_WR = CPU_WR;
            HAL_RFSH = CPU_RFSH;
            HAL_Cycle();

            MMU_CP = (!HAL_BANK) | MMU_Q5;
            if (MMU_CP == LOW || MMU_CLR == LOW)
            {
                MMU_D0 = cpuData & 1;
                MMU_D1 = (cpuData >> 1) & 1;
                MMU_D2 = (cpuData >> 2) & 1;
                MMU_D3 = (cpuData >> 3) & 1;
                MMU_D4 = (cpuData >> 4) & 1;
                MMU_D5 = (cpuData >> 5) & 1;
                MMU_Cycle();
            }

            pcfAddressIn = cpuAddress & 0x3fff;
            PCF_TS1 = HAL_UA15;
            PCF_TS2 = HAL_UA14;
            PCF_MREQ = CPU_MREQ;
            PCF_A15 = HAL_ULA15;
            PCF_RD = CPU_RD;
            PCF_WR = CPU_WR;
            PCF_Cycle();

            ulaKeyData = 0b00011111;
            *keyData[CPU_A8] &= keyRow[0];
            *keyData[CPU_A9] &= keyRow[1];
            *keyData[CPU_A10] &= keyRow[2];
            *keyData[CPU_A11] &= keyRow[3];
            *keyData[CPU_A12] &= keyRow[4];
            *keyData[CPU_A13] &= keyRow[5];
            *keyData[CPU_A14] &= keyRow[6];
            *keyData[CPU_A15] &= keyRow[7];
        }

        PSG_CLOCK = ULA_C;
        PSG_RESET = BUS_RESET;
        PSG_BDIR = HAL_PSG & CPU_RD;
        PSG_BC1 = HAL_PSG & CPU_A14;
        psgDataIn = cpuData;
        PSG_Cycle();

        // the bus reset line should ideally be reset externally
        //  but there is no way to inject that whilst in this loop
        BUS_RESET = HIGH;

        // video output
        *(screen + column++) = tvColour[ULA_R] & tvBright[ULA_BRIGHT];
        *(screen + column++) = tvColour[ULA_G] & tvBright[ULA_BRIGHT];
        *(screen + column++) = tvColour[ULA_B] & tvBright[ULA_BRIGHT];
        if (ULA_SYNC & SYNC_HORZ)
        {
            ULA_SYNC &= SYNC_VERT;
            screen += WIDTH * BPP;
            column = 0;
        }

        // tape input
        if (Timer_Update(&timerTape)) // maintain constant tape speed
        {
            tape = TAPE_Input();
        }

        ULA_EAR = BUFFER(audioInput, read) | tape;

        samples += (ULA_MIC | (ULA_EAR << 1)); // speaker[2] + tape[1] + mic[0]
        count++;

        // downsample audio to SAMPLERATE
        if (Timer_Update(&timerAudio) == 0)
        {
            continue;
        }

        if (audioInput.read != audioInput.write)
        {
            audioInput.read++;
        }

        BUFFER(audioOutput, write + LEFT) = (samples << 10) / count;
        BUFFER(audioOutput, write + RIGHT) = (samples << 10) / count;
        BUFFER(audioOutput, write + LEFT) += *audioMap[LEFT][0];
        BUFFER(audioOutput, write + LEFT) += *audioMap[LEFT][1];
        BUFFER(audioOutput, write + LEFT) += *audioMap[LEFT][2];
        BUFFER(audioOutput, write + RIGHT) += *audioMap[RIGHT][0];
        BUFFER(audioOutput, write + RIGHT) += *audioMap[RIGHT][1];
        BUFFER(audioOutput, write + RIGHT) += *audioMap[RIGHT][2];

        audioOutput.write += 2;

        samples = 0;
        count = 0;
    }
    while (ULA_SYNC ^ SYNC_VERT);
}

void SPECTRUM_Reset()
{
    BUS_RESET = LOW;
}

// audio -----------------------------------------------------------------------
void SPECTRUM_AudioOut(short out[2], int *sync)
{
    static int      samples = 0;

    if (samples == 0)
    {
        samples = SAMPLES;
        *sync = TRUE;
    }
    samples--;

    out[LEFT] = BUFFER(audioOutput, read + LEFT);
    out[RIGHT] = BUFFER(audioOutput, read + RIGHT);

    if (audioOutput.read != audioOutput.write)
    {
        audioOutput.read += 2;
    }
}

void SPECTRUM_AudioIn(short in)
{
    BUFFER(audioInput, write) = in;

    audioInput.write++;
}

void SPECTRUM_AudioSetup(int setup)
{
    if (setup == AY_ABC)
    {
        audioMap[LEFT][0] = &PSG_A;
        audioMap[LEFT][1] = &PSG_B;
        audioMap[LEFT][2] = &silence;
        audioMap[RIGHT][0] = &PSG_B;
        audioMap[RIGHT][1] = &PSG_C;
        audioMap[RIGHT][2] = &silence;
    }
    else if (setup == AY_ACB)
    {
        audioMap[LEFT][0] = &PSG_A;
        audioMap[LEFT][1] = &PSG_C;
        audioMap[LEFT][2] = &silence;
        audioMap[RIGHT][0] = &PSG_C;
        audioMap[RIGHT][1] = &PSG_B;
        audioMap[RIGHT][2] = &silence;
    }
    else if (setup == AY_MONO)
    {
        audioMap[LEFT][0] = &PSG_A;
        audioMap[LEFT][1] = &PSG_B;
        audioMap[LEFT][2] = &PSG_C;
        audioMap[RIGHT][0] = &PSG_A;
        audioMap[RIGHT][1] = &PSG_B;
        audioMap[RIGHT][2] = &PSG_C;
    }
}

// video -----------------------------------------------------------------------
void SPECTRUM_UlaType(int type)
{
    if (type == ULA_48K || type == ULA_128K)
    {
        Timer_Set(&timerAudio, SAMPLERATE, ULA_Type(type) * FPS);
        Timer_Set(&timerTape, SECOND, timerAudio.divisor);
    }

    if (type == ULA_48K)
    {
        tvTopLine = 0;
    }
    else if (type == ULA_128K)
    {
        tvTopLine = WIDTH * BPP;
    }
}

// input -----------------------------------------------------------------------
void SPECTRUM_Keyboard(int key, int state)
{
    const MAP       *map = &keyMap[key];

    keyRow[map->row] |= (1 << map->bit);
    keyRow[map->row] &= ~(state << map->bit); // state: 1=up 0=down
}

void Joystick_Input(int joy, int bit, int state)
{
    SPECTRUM_Keyboard(joyMap[joy][bit], state);
}

int SPECTRUM_GetJoyKey(int joy, int bit)
{
    return joyMap[joy][bit];
}

void SPECTRUM_SetJoyKey(int joy, int bit, int key)
{
    joyMap[joyData[key][0]][joyData[key][1]] = joyMap[joy][bit];
    joyData[joyMap[joy][bit]][0] = joyData[key][0];
    joyData[joyMap[joy][bit]][1] = joyData[key][1];

    joyData[key][0] = joy;
    joyData[key][1] = bit;
    joyMap[joy][bit] = key;
}

void SPECTRUM_JoystickSelect(int joy)
{
    if (joy == JOY_SINCLAIR)
    {
        SPECTRUM_Joystick = Sinclair_Input;
    }
    else if (joy == JOY_CURSOR)
    {
        SPECTRUM_Joystick = Cursor_Input;
    }
    else if (joy == JOY_KEMPSTON)
    {
        SPECTRUM_Joystick = Kempston_Input;
    }
    else if (joy == JOY_FULLER)
    {
        SPECTRUM_Joystick = Fuller_Input;
    }
    else if (joy == JOY_PROGRAM)
    {
        SPECTRUM_Joystick = Joystick_Input;
    }
}
