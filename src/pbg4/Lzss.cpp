// Copyright (c) 1996 Mark Nelson
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "Lzss.hpp"
#if defined(__PS2__) && !defined(TH07_PS2_NO_LOAD_PUMP)
#include "../ps2audio.hpp"
#endif

#include <cstdlib>

#define LZSS_LOOKAHEAD_SIZE ((1 << LZSS_LENGTH_BITS) + 2)
#define LZSS_DICTSIZE_MASK (LZSS_DICTSIZE - 1)
#define LZSS_DICTPOS_MOD(pos, amount) ((pos + amount) & LZSS_DICTSIZE_MASK)

Lzss::LzssNode g_LzssTree[LZSS_DICTSIZE + 1];
u8 g_LzssDictionary[LZSS_DICTSIZE];

#define FALSE 0

#define ENC_NEXT_BIT()                                                                             \
    inBitMask >>= 1;                                                                               \
    if (inBitMask == 0)                                                                            \
    {                                                                                              \
        *dstCursor++ = curByte;                                                                    \
        checksum += curByte;                                                                       \
        curByte = 0;                                                                               \
        inBitMask = 0x80;                                                                          \
    }

#define ENC_WRITE_FLAG_BIT(bit)                                                                    \
    if (bit)                                                                                       \
    {                                                                                              \
        curByte |= inBitMask;                                                                      \
    }                                                                                              \
    ENC_NEXT_BIT();

#define ENC_WRITE_BITS(bitCount, condition)                                                        \
    bitfieldMask = 0x1 << (bitCount - 1);                                                          \
    while (bitfieldMask != 0)                                                                      \
    {                                                                                              \
        if (condition)                                                                             \
        {                                                                                          \
            curByte |= inBitMask;                                                                  \
        }                                                                                          \
        ENC_NEXT_BIT();                                                                            \
        bitfieldMask >>= 1;                                                                        \
    }

u8 *Lzss::Compress(u8 *src, i32 srcLen, i32 *outSize)
{
    i32 i;
    i32 bytesToCopyToDict;
    i32 lookAheadBytes;
    i32 dictValue;
    u32 bitfieldMask;

    u8 inBitMask = 0x80;
    u32 curByte = 0;
    u32 checksum = 0;
    (void)checksum;

    u8 *dst = (u8 *)malloc(srcLen * 2);
    if (dst == NULL)
    {
        return NULL;
    }

    u8 *srcCursor = src;
    u8 *dstCursor = dst;
    *outSize = 0;

    InitializeDictionary();

    u32 dictHead = 1;
    for (i = 0; i < LZSS_LOOKAHEAD_SIZE; i++)
    {
        if (srcCursor - src >= srcLen)
        {
            dictValue = -1;
        }
        else
        {
            dictValue = *srcCursor++;
        }

        if (dictValue == -1)
        {
            break;
        }

        g_LzssDictionary[dictHead + i] = dictValue;
    }

    lookAheadBytes = i;
    InitTree(dictHead);
    i32 matchLength = 0;
    i32 matchOffset = 0;

    while (lookAheadBytes > 0)
    {
        if (matchLength > lookAheadBytes)
        {
            matchLength = lookAheadBytes;
        }

        if (matchLength <= 2)
        {
            bytesToCopyToDict = 1;

            ENC_WRITE_FLAG_BIT(1);
            ENC_WRITE_BITS(8, (bitfieldMask & g_LzssDictionary[dictHead]) != 0);
        }
        else
        {
            ENC_WRITE_FLAG_BIT(0);
            ENC_WRITE_BITS(LZSS_OFFSET_BITS, (bitfieldMask & matchOffset) != 0);
            ENC_WRITE_BITS(LZSS_LENGTH_BITS, (bitfieldMask & (matchLength - 3)) != 0);

            bytesToCopyToDict = matchLength;
        }

        for (i = 0; i < bytesToCopyToDict; i++)
        {
            DeleteString(LZSS_DICTPOS_MOD(dictHead, LZSS_LOOKAHEAD_SIZE));

            if (srcCursor - src >= srcLen)
            {
                dictValue = -1;
            }
            else
            {
                dictValue = *srcCursor++;
            }

            if (dictValue == -1)
            {
                lookAheadBytes--;
            }
            else
            {
                g_LzssDictionary[LZSS_DICTPOS_MOD(dictHead, LZSS_LOOKAHEAD_SIZE)] = dictValue;
            }

            dictHead = LZSS_DICTPOS_MOD(dictHead, 1);

            if (lookAheadBytes != 0)
            {
                matchLength = AddString(dictHead, &matchOffset);
            }
        }
    }

    ENC_WRITE_FLAG_BIT(0);
    ENC_WRITE_BITS(LZSS_OFFSET_BITS, FALSE);

    *outSize = dstCursor - dst;
    return dst;
}

// Bit reader for the compressed stream: MSB first, and zero bits after the end of the input. It reads whole bytes into a
// 32-bit buffer, so each field costs a few shifts instead of one loop iteration per bit.
struct LzssBitReader
{
    const u8 *cur;
    const u8 *end;
    u32 buf;
    u32 count;

    u32 Read(u32 bits)
    {
        while (count < bits)
        {
            buf = (buf << 8) | (cur < end ? *cur++ : 0);
            count += 8;
        }
        count -= bits;
        return (buf >> count) & ((1u << bits) - 1);
    }
};

u8 *Lzss::Decompress(u8 *src, i32 srcLen, u8 *dst, u32 decompressedSize)
{
    i32 i;
    u32 matchOffset;
    u32 inBits;
    i32 matchLength;
    u32 dictValue;

    const bool ownsDst = (dst == NULL);
    if (dst == NULL)
    {
        dst = (u8 *)malloc(decompressedSize);
        if (dst == NULL)
        {
            return NULL;
        }
    }
    u8 *const dstEnd = dst + decompressedSize;

    LzssBitReader in = {src, src + srcLen, 0, 0};
    u8 *dstCursor = dst;
    u32 dictHead = 1;

#if defined(__PS2__) && !defined(TH07_PS2_NO_LOAD_PUMP)
    // Decompressing a large entry takes long enough to dry up the audio queue (see AnmManager.cpp): top it up every
    // 64 KB of output. TH07_PS2_NO_LOAD_PUMP removes this.
    u8 *nextPump = dst + 0x10000;
#endif
    for (;;)
    {
#if defined(__PS2__) && !defined(TH07_PS2_NO_LOAD_PUMP)
        if (dstCursor >= nextPump)
        {
            nextPump += 0x10000;
            ps2audio_pump();
        }
#endif
        if (in.Read(1))
        {
            // Literal byte: next 8 bits
            inBits = in.Read(8);
            if (dstCursor >= dstEnd)
            {
                goto dst_overflow;
            }
            *dstCursor++ = (u8)inBits;
            g_LzssDictionary[dictHead] = (u8)inBits;
            dictHead = LZSS_DICTPOS_MOD(dictHead, 1);
        }
        else
        {
            // Copy from dictionary: 13 bit offset (0 ends the stream), then 4 bit length
            matchOffset = in.Read(13);
            if (matchOffset == 0)
            {
                break;
            }

            // The 4 bit length is 3 less than the copied byte count
            matchLength = (i32)in.Read(4) + 3;
            for (i = 0; i < matchLength; i++)
            {
                dictValue = g_LzssDictionary[LZSS_DICTPOS_MOD(matchOffset, i)];
                if (dstCursor >= dstEnd)
                {
                    goto dst_overflow;
                }
                *dstCursor++ = (u8)dictValue;
                g_LzssDictionary[dictHead] = (u8)dictValue;
                dictHead = LZSS_DICTPOS_MOD(dictHead, 1);
            }
        }
    }

    return dst;

dst_overflow:
    // Corrupt or mismatching archive: the stream wants to write past the size recorded in the header
    if (ownsDst)
    {
        free(dst);
    }
    return NULL;
}

void Lzss::InitTree(i32 root)
{
    g_LzssTree[LZSS_DICTSIZE].rightChild = root;
    g_LzssTree[root].parent = LZSS_DICTSIZE;
    g_LzssTree[root].rightChild = 0;
    g_LzssTree[root].leftChild = 0;
}

void Lzss::InitializeDictionary()
{
    i32 i;

    for (i = 0; i < LZSS_DICTSIZE; i++)
    {
        g_LzssDictionary[i] = 0;
    }
    for (i = 0; i < LZSS_DICTSIZE + 1; i++)
    {
        g_LzssTree[i].parent = 0;
        g_LzssTree[i].leftChild = 0;
        g_LzssTree[i].rightChild = 0;
    }
}

i32 Lzss::AddString(i32 node, i32 *matchPosition)
{
    i32 delta;
    i32 *child;
    i32 i;

    if (node == 0)
    {
        return 0;
    }

    i32 testNode = g_LzssTree[LZSS_DICTSIZE].rightChild;
    i32 matchLength = 0;
    for (;;)
    {
        for (i = 0; i < 0x12; i++)
        {
            delta = (u32)g_LzssDictionary[(node + i) & 0x1fff] -
                    (u32)g_LzssDictionary[(testNode + i) & 0x1fff];
            if (delta != 0)
            {
                break;
            }
        }
        if (i >= matchLength)
        {
            matchLength = i;
            *matchPosition = testNode;
            if (matchLength >= 0x12)
            {
                ReplaceNode(testNode, node);
                return matchLength;
            }
        }
        if (delta >= 0)
        {
            child = &g_LzssTree[testNode].rightChild;
        }
        else
        {
            child = &g_LzssTree[testNode].leftChild;
        }
        if (*child == 0)
        {
            *child = node;
            g_LzssTree[node].parent = testNode;
            g_LzssTree[node].rightChild = 0;
            g_LzssTree[node].leftChild = 0;
            return matchLength;
        }
        testNode = *child;
    }
}

void Lzss::DeleteString(i32 node)
{
    if (g_LzssTree[node].parent == 0)
    {
        return;
    }

    if (g_LzssTree[node].rightChild == 0)
    {
        ContractNode(node, g_LzssTree[node].leftChild);
    }
    else if (g_LzssTree[node].leftChild == 0)
    {
        ContractNode(node, g_LzssTree[node].rightChild);
    }
    else
    {
        i32 iVar1 = FindNextNode(node);
        DeleteString(iVar1);
        ReplaceNode(node, iVar1);
    }
}

void Lzss::ContractNode(i32 firstNode, i32 secondNode)
{
    g_LzssTree[secondNode].parent = g_LzssTree[firstNode].parent;
    if (g_LzssTree[g_LzssTree[firstNode].parent].rightChild == firstNode)
    {
        g_LzssTree[g_LzssTree[firstNode].parent].rightChild = secondNode;
    }
    else
    {
        g_LzssTree[g_LzssTree[firstNode].parent].leftChild = secondNode;
    }
    g_LzssTree[firstNode].parent = 0;
}

void Lzss::ReplaceNode(i32 oldNode, i32 newNode)
{
    i32 parent = g_LzssTree[oldNode].parent;

    if (g_LzssTree[parent].leftChild == oldNode)
    {
        g_LzssTree[parent].leftChild = newNode;
    }
    else
    {
        g_LzssTree[parent].rightChild = newNode;
    }

    g_LzssTree[newNode] = g_LzssTree[oldNode];
    g_LzssTree[g_LzssTree[newNode].leftChild].parent = newNode;
    g_LzssTree[g_LzssTree[newNode].rightChild].parent = newNode;
    g_LzssTree[oldNode].parent = 0;
}

i32 Lzss::FindNextNode(i32 startNode)
{
    i32 node = g_LzssTree[startNode].leftChild;
    while (g_LzssTree[node].rightChild != 0)
    {
        node = g_LzssTree[node].rightChild;
    }
    return node;
}
