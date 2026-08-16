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

#include "spectrum.h"

// pulse -----------------------------------------------------------------------
#define CURPULSE(p)     curPulse = &p; pulseDo.lambda = p.lambda; pulseDo.repeat = p.repeat

typedef struct
{
    int     lambda;
    int     repeat;
}
PULSE;

static PULSE            pulsePilot[2] = {{2168, 8064}, {2168, 3224}};
static PULSE            pulseSync1 = {667, 1}, pulseSync2 = {735, 1};
static PULSE            pulseBit[2] = {{855, 2}, {1710, 2}};
static PULSE            pulseSilence = {SECOND, 1};
static PULSE            pulseDo = {1, 1};
static PULSE            *curPulse = &pulseSilence;

static int              pulseStage = 0;
static short            pulseWave = 0;

static BYTE             dataByte;
static int              dataCount;

// blocks ----------------------------------------------------------------------
#define LE16(d)         (d[0] | (d[1] << 8))

#define BLOCKCOUNT      tapeBlock.prev->index

#define OUTPUT(b, c)    SYS_Print(" %*i | %.10s | %s | %5i | %s", c, b->index, b->name, b->type, b->length - 2, b->checksum == 0 ? " ok " : "FAIL");

typedef struct _BLOCK   BLOCK;
struct _BLOCK
{
    BLOCK       *prev, *next;
    int         index;
    int         length;
    BYTE        *data, *end;
    BYTE        *pos;
    int         id;
    char        *type;
    char        name[10];
    BYTE        checksum;
};

static BLOCK            tapeBlock = {.prev = &tapeBlock, .next = &tapeBlock, .index = 0};
static BLOCK            *curBlock = &tapeBlock;

static char             *blockType[5] =
{
    "Program        ",
    "Number Array   ",
    "Character Array",
    "Code           ",
    " - - - - - - - "
};

// tape ------------------------------------------------------------------------
static int      tapeLoaded = FALSE;
static int      tapePlaying = FALSE;
static int      tapeFastSpeed = FALSE;
static int      tapeReadOnly = FALSE;

// pulse -----------------------------------------------------------------------
static void CheckPulse()
{
    if (pulseStage == 0)
    {
        CURPULSE(pulsePilot[curBlock->id]);
        pulseSilence.lambda = curBlock->id == 0 ? SECOND : SECOND * 2;
        pulseWave = 0;
        pulseStage = 1;

        curBlock->pos = curBlock->data;
    }
    else if (pulseStage == 1)
    {
        CURPULSE(pulseSync1);
        pulseStage = 2;
    }
    else if (pulseStage == 2)
    {
        CURPULSE(pulseSync2);
        pulseStage = 3;

        dataCount = 0;
    }
    else if (dataCount < 8 || curBlock->pos < curBlock->end)
    {
        dataCount &= 7;
        if (dataCount == 0)
        {
            dataByte = *curBlock->pos++;
        }

        CURPULSE(pulseBit[dataByte >> 7]);
        dataByte <<= 1;
        dataCount++;
    }
    else
    {
        curBlock = curBlock->next;

        if (curBlock->index == 0)
        {
            tapePlaying = FALSE;
        }
        else
        {
            CURPULSE(pulseSilence);
            pulseStage = 0;
        }
    }
}

short TAPE_Input()
{
    if (tapeLoaded == TRUE && tapePlaying == TRUE && tapeFastSpeed == FALSE)
    {
        if (--pulseDo.lambda == 0)
        {
            pulseWave ^= 1;
            pulseDo.lambda = curPulse->lambda;
            if (--pulseDo.repeat == 0)
            {
                CheckPulse();
            }
        }
    }

    return pulseWave;
}

// blocks ----------------------------------------------------------------------
static BLOCK *NewBlock(int length)
{
    BLOCK       *block = (BLOCK *)SYS_Malloc(sizeof(BLOCK));

    block->index = BLOCKCOUNT + 1;
    block->length = length;
    block->data = SYS_Malloc(length);
    block->end = block->data + length;
    block->pos = block->data;

    block->prev = tapeBlock.prev;
    block->next = &tapeBlock;
    tapeBlock.prev->next = block;
    tapeBlock.prev = block;

    return block;
}

static void FreeBlocks()
{
    BLOCK       *block = tapeBlock.next;

    while (block->index > 0)
    {
        SYS_Free(block->data);
        block = block->next;
        SYS_Free(block->prev);
    }

    tapeBlock.next = &tapeBlock;
    tapeBlock.prev = &tapeBlock;
}

// tape ------------------------------------------------------------------------
static void GetTapeText(BLOCK *block)
{
    int     i;
    char    *c;

    if (block->id == 0)
    {
        block->type = blockType[*(block->data + 1) & 3];
        c = (char *)(block->data + 2);
        for (i = 0; i < 10; i++, c++)
        {
            if (*c < ' ' || *c > 127)
            {
                block->name[i] = '.';
            }
            else
            {
                block->name[i] = *c;
            }
        }
    }
    else
    {
        block->type = blockType[4];
        for (i = 0; i < 10; i++)
        {
            block->name[i] = ' ';
        }
    }
}

static int TapeLoad(BYTE *data, int size)
{
    BLOCK       *block;
    int         length;

    while (size > 0)
    {
        if (size < 2)
        {
            return 1;
        }
        size -= 2;
        length = LE16(data);
        if (size < length || length < 2)
        {
            return 1;
        }

        data += sizeof(WORD);

        size -= length;

        block = NewBlock(length);
        block->checksum = 0x00;
        while (length-- > 0)
        {
            block->checksum ^= *data;
            *block->pos++ = *data++;
        }

        block->id = *block->data == 0x00 ? 0 : 1; // header/data
        GetTapeText(block);
    }

    return 0;
}

static int Digit(int number, int count)
{
    if (number > 9)
    {
        return Digit(number / 10, count + 1);
    }

    return count;
}

void TAPE_Load(BYTE *data, int size, int readonly)
{
    BLOCK       *block;
    int         count, c;
    int         error;

    tapeReadOnly = readonly;

    tapeLoaded = FALSE;

    error = TapeLoad(data, size);

    curBlock = &tapeBlock;

    count = BLOCKCOUNT;
    if (count > 0)
    {
        c = Digit(count, 1);

        block = tapeBlock.next;
        while (block->index > 0)
        {
            OUTPUT(block, c);

            block = block->next;
        }
        TAPE_Rewind(0);
    }
    else if (error == 0)
    {
        SYS_Print(" Empty tape!");
    }
    else
    {
        SYS_Print(" Invalid tape data !");
        return;
    }

    if (error == 1)
    {
        // this could be assumed to be data that could be over written
        // thoughts?
        tapeReadOnly = TRUE; // prevent saving
        SYS_Print(" Unknown trailing data");
    }

    tapeLoaded = TRUE;
}

int TAPE_BlockCount()
{
    return BLOCKCOUNT;
}

int TAPE_Rewind(int index)
{
    if (curBlock->index == 0 || index == 0)
    {
        curBlock = tapeBlock.next;
    }
    else if ((curBlock->pos == curBlock->data || pulseStage == 0) && curBlock->prev->index > 0)
    {
        curBlock = curBlock->prev;
    }

    pulseDo.lambda = 1;
    pulseDo.repeat = 1;
    pulseStage = 0;

    if (curBlock->index == 1 && index == 0)
    {
        tapePlaying = FALSE;
    }

    return curBlock->index;
}

int TAPE_FastForward()
{
    if (curBlock->index == 0)
    {
        curBlock = tapeBlock.next;
    }
    else if (curBlock->next->index > 0)
    {
        curBlock = curBlock->next;
    }
    else
    {
        // last block so no point in f/f
        return curBlock->index;
    }

    pulseDo.lambda = 1;
    pulseDo.repeat = 1;
    pulseStage = 0;

    return curBlock->index;
}

void TAPE_Eject()
{
    FreeBlocks();

    tapePlaying = FALSE;
    tapeLoaded = FALSE;
    curBlock = &tapeBlock;
}

int TAPE_Ended()
{
    return curBlock->index == 0 ? TRUE : FALSE;
}

int TAPE_Playing()
{
    if (TAPE_Ended() == FALSE && tapeFastSpeed == FALSE)
    {
        tapePlaying ^= 1;
    }

    return tapePlaying;
}

int TAPE_Loaded()
{
    return tapeLoaded;
}

void TAPE_SpeedToggle()
{
    if (!tapePlaying)
    {
        tapeFastSpeed ^= 1;
    }
}

int TAPE_FastSpeed()
{
    return tapeFastSpeed == TRUE;
}

// fast loading/saving ---------------------------------------------------------
#include "bus.h"

static BYTE     tapeRom[0x4000] =
{
    [0 ... 0x04bf] = 0,
    0x00, 0x00, 0x21, 0x3f, 0x05, 0xe5, 0xf3, 0xcd, 0xcb, 0x04, 0xc9, 0x4f, 0x7b, 0xd3, 0xbf, 0x7a,
    0xd3, 0xbf, 0x79, 0xd3, 0xbf, 0xdd, 0x7e, 0x00, 0xd3, 0xbf, 0xa9, 0x4f, 0xdd, 0x23, 0x1b, 0x7a,
    0xb3, 0x20, 0xf2, 0x79, 0xd3, 0xbf, 0x37, 0xc9, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    [0x04f0 ... 0x054f] = 0,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x14, 0x08, 0x15, 0xf3, 0x00, 0x00, 0x00, 0x00, 0x21, 0x3f,
    0x05, 0xe5, 0xdb, 0xfe, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xbf, 0xc0, 0xcd, 0x70, 0x05, 0xc9,
    0x08, 0xd0, 0x4f, 0xdb, 0xbf, 0xa9, 0xc0, 0xdb, 0xbf, 0xdd, 0x77, 0x00, 0xa9, 0x4f, 0xdd, 0x23,
    0x1b, 0x7a, 0xb3, 0x20, 0xf2, 0xdb, 0xbf, 0xa9, 0xfe, 0x01, 0xc9
};

void TAPE_Cycle()
{
    static int      rom48 = 0, exit = 0; // flip flops
    static int      rcvd = 0;
    static BYTE     size[2];

    if (BUS_IORQ == LOW && BUS_WR == LOW && (!BUS_A15) && (!BUS_A1))
    {
        // we need to monitor if the 128k roms swap
        //  as we should only override the subroutines in the 48k rom
        rom48 = (busDataIn & 0x10) >> 4; // 0=128k, 1=48k
    }

    BUS_ROMCS |= ((!BUS_RESET) | exit);
    exit &= (!BUS_ROMCS);

    if (BUS_ROMCS == HIGH && rom48 && tapeFastSpeed && BUS_M1 == LOW && BUS_MREQ == LOW && BUS_RD == LOW)
    {
        if (busAddress == 0x0556 || busAddress == 0x056c)
        {
            curBlock->pos = curBlock->data;
        }
        else if ((busAddress == 0x04c2 || busAddress == 0x0992) && tapeReadOnly == FALSE)
        {
            rcvd = 0;
        }
        else
        {
            return;
        }

        BUS_ROMCS = LOW;
    }

    if (BUS_ROMCS == LOW)
    {
        if (BUS_MREQ == LOW && BUS_RD == LOW)
        {
            if ((!BUS_A15) && (!BUS_A14))
            {
                busDataOut = tapeRom[busAddress];
                busState = LOW;
            }

            if (busAddress == 0x056f && BUS_M1 == LOW)
            {
                if (curBlock->index > 0)
                {
                    curBlock = curBlock->next;
                }
            }
            else if ((busAddress != 0x04ca && busAddress != 0x993) || BUS_M1 == HIGH)
            {
                return;
            }

            exit = 1;
        }
        else if (BUS_IORQ == LOW && (!BUS_A6))
        {
            if (BUS_RD == LOW && curBlock->index > 0 && curBlock->pos < curBlock->end)
            {
                busDataOut &= *curBlock->pos++;
                busState = LOW;
            }
            else if (BUS_WR == LOW)
            {
                if (rcvd < 2)
                {
                    size[rcvd] = busDataIn;
                    rcvd++;
                    if (rcvd == 2)
                    {
                        curBlock = NewBlock(LE16(size) + 2);
                        SYS_Print("\nSaving data (size: %i)", LE16(size));
                    }
                }
                else if (curBlock->index > 0 && curBlock->pos < curBlock->end)
                {
                    *curBlock->pos++ = busDataIn;
                    if (curBlock->pos == curBlock->end)
                    {
                        FILE_Write(curBlock->data, curBlock->length);
                    }
                }
            }
        }
    }
}
