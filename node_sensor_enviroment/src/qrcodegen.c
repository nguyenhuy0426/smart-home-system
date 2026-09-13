/* 
 * QR Code generator library (C)
 * 
 * Copyright (c) Project Nayuki. (MIT License)
 * https://www.nayuki.io/page/qr-code-generator-library
 */

#include "qrcodegen.h"
#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

static const int8_t ECC_CODEWORDS_PER_BLOCK[4][41] = {
    // Version: (0), 1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40    Error correction level
    {-1,  7, 10, 15, 20, 26, 18, 20, 24, 30, 18, 20, 24, 26, 30, 22, 24, 28, 30, 28, 28, 28, 28, 30, 30, 26, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},  // Low
    {-1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26, 26, 26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28},  // Medium
    {-1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24, 28, 26, 24, 20, 30, 24, 28, 28, 26, 30, 28, 30, 30, 30, 30, 28, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},  // Quartile
    {-1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28, 24, 28, 22, 24, 24, 30, 28, 28, 26, 28, 30, 24, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30},  // High
};

static const int8_t NUM_ERROR_CORRECTION_BLOCKS[4][41] = {
    // Version: (0), 1, 2, 3, 4, 5, 6, 7, 8, 9,10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40    Error correction level
    {-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4,  6,  6,  6,  6,  7,  8,  8,  9,  9, 10, 12, 12, 12, 13, 14, 15, 16, 17, 18, 19, 19, 20, 21, 22, 24, 25},  // Low
    {-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17, 17, 18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49},  // Medium
    {-1, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8,10,12,16, 12, 17, 16, 18, 21, 20, 23, 23, 25, 27, 29, 34, 34, 35, 38, 40, 43, 45, 48, 51, 53, 56, 59, 62, 65, 68},  // Quartile
    {-1, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8,11,11,16,16, 18, 16, 19, 21, 25, 25, 25, 34, 30, 32, 35, 37, 40, 42, 45, 48, 51, 54, 57, 60, 63, 66, 70, 74, 77, 81},  // High
};

/* Highest QR version this encoder can produce. Versions 7 and up need the two
 * 6x3 version information blocks, which are not drawn here. Capping at 6 also
 * keeps the scratch buffers small enough for the display and UI tasks: sized
 * for version 40 they gave qrcodegen_encodeText an 8560-byte frame, more than
 * either task's FreeRTOS stack. */
#define QRCODEGEN_MAX_SUPPORTED_VERSION 6

/* getNumRawDataModules(6) / 8 -- the most codewords any supported version
 * interleaves. */
#define QRCODEGEN_MAX_RAW_CODEWORDS 172

static const char ALPHANUMERIC_CHARSET[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";

/* Number of data modules (in bits) once every function pattern is subtracted,
 * per ISO/IEC 18004. The hand-rolled subtraction this replaced double-counted
 * the finder/timing overlaps and came out 6 bits short at version 3, which is
 * half of why drawCodewords could never place its last codeword. The result is
 * not a multiple of 8 for most versions; the leftover remainder bits stay
 * blank, which is what the QR specification requires. */
static int getNumRawDataModules(int ver) {
    int result = (16 * ver + 128) * ver + 64;
    if (ver >= 2) {
        int numAlign = ver / 7 + 2;
        result -= (25 * numAlign - 10) * numAlign - 55;
        if (ver >= 7)
            result -= 36;
    }
    return result;
}

/* Alignment pattern centre coordinates (ISO/IEC 18004 Annex E). Both the
 * function module map and the pattern drawing read from here so the two can no
 * longer drift apart. Returns 0 for version 1, which has no alignment
 * patterns. */
static int getAlignmentPatternPositions(int version, int result[7]) {
    if (version == 1)
        return 0;
    int numAlign = version / 7 + 2;
    int step = (version == 32) ? 26
            : (version * 4 + numAlign * 6 + 1) / (numAlign * 2 - 2) * 2;
    for (int i = numAlign - 1, pos = version * 4 + 10; i >= 1; i--, pos -= step)
        result[i] = pos;
    result[0] = 6;
    return numAlign;
}

static int getNumDataCodewords(int ver, enum qrcodegen_Ecc ecl) {
    return getNumRawDataModules(ver) / 8 - ECC_CODEWORDS_PER_BLOCK[(int)ecl][ver] * NUM_ERROR_CORRECTION_BLOCKS[(int)ecl][ver];
}

static bool getBit(uint32_t x, int i) {
    return ((x >> i) & 1) != 0;
}

int qrcodegen_getSize(const uint8_t qrcode[]) {
    assert(qrcode != NULL);
    int result = qrcode[0];
    assert((qrcodegen_VERSION_MIN * 4 + 17) <= result && result <= (qrcodegen_VERSION_MAX * 4 + 17));
    return result;
}

bool qrcodegen_getModule(const uint8_t qrcode[], int x, int y) {
    assert(qrcode != NULL);
    int size = qrcode[0];
    if (0 <= x && x < size && 0 <= y && y < size) {
        int index = y * size + x;
        return getBit(qrcode[(index >> 3) + 1], index & 7);
    }
    return false;
}

static void setModule(uint8_t qrcode[], int x, int y, bool isDark) {
    assert(qrcode != NULL);
    int size = qrcode[0];
    if (0 <= x && x < size && 0 <= y && y < size) {
        int index = y * size + x;
        int bitIndex = index & 7;
        int byteIndex = (index >> 3) + 1;
        if (isDark)
            qrcode[byteIndex] |= 1 << bitIndex;
        else
            qrcode[byteIndex] &= ~(1 << bitIndex);
    }
}

static void setModuleBounded(uint8_t qrcode[], int x, int y, bool isDark) {
    int size = qrcode[0];
    if (0 <= x && x < size && 0 <= y && y < size)
        setModule(qrcode, x, y, isDark);
}

static void appendBitsToBuffer(uint32_t val, int numBits, uint8_t buffer[], int *bitLen) {
    assert(0 <= numBits && numBits <= 16 && (unsigned long)val < (1UL << numBits));
    for (int i = numBits - 1; i >= 0; i--, (*bitLen)++)
        buffer[*bitLen >> 3] |= ((val >> i) & 1) << (7 - (*bitLen & 7));
}

static void reedSolomonComputeDivisor(int degree, uint8_t result[]) {
    assert(1 <= degree && degree <= 255);
    memset(result, 0, (size_t)degree * sizeof(result[0]));
    result[degree - 1] = 1;
    
    uint8_t root = 1;
    for (int i = 0; i < degree; i++) {
        for (int j = 0; j < degree; j++) {
            uint8_t prod = 0;
            if (result[j] != 0 && root != 0) {
                // Galois field multiplication in GF(2^8)
                uint8_t p = 0;
                uint8_t a = result[j], b = root;
                for (int k = 0; k < 8; k++) {
                    if ((b & 1) != 0) p ^= a;
                    uint8_t hi = a & 0x80;
                    a = (uint8_t)(a << 1);
                    if (hi != 0) a ^= 0x1D;
                    b >>= 1;
                }
                prod = p;
            }
            result[j] = prod;
            if (j + 1 < degree)
                result[j] ^= result[j + 1];
        }
        // Multiply root by 2 in GF(2^8)
        uint8_t hi = root & 0x80;
        root = (uint8_t)(root << 1);
        if (hi != 0) root ^= 0x1D;
    }
}

static void reedSolomonComputeRemainder(const uint8_t data[], int dataLen,
        const uint8_t divisor[], int degree, uint8_t remainder[]) {
    assert(1 <= degree && degree <= 255);
    memset(remainder, 0, (size_t)degree * sizeof(remainder[0]));
    for (int i = 0; i < dataLen; i++) {
        uint8_t factor = data[i] ^ remainder[0];
        memmove(&remainder[0], &remainder[1], (size_t)(degree - 1) * sizeof(remainder[0]));
        remainder[degree - 1] = 0;
        for (int j = 0; j < degree; j++) {
            if (factor != 0 && divisor[j] != 0) {
                uint8_t p = 0, a = divisor[j], b = factor;
                for (int k = 0; k < 8; k++) {
                    if ((b & 1) != 0) p ^= a;
                    uint8_t hi = a & 0x80;
                    a = (uint8_t)(a << 1);
                    if (hi != 0) a ^= 0x1D;
                    b >>= 1;
                }
                remainder[j] ^= p;
            }
        }
    }
}

static void initializeFunctionModules(int version, uint8_t qrcode[]) {
    int size = version * 4 + 17;
    memset(qrcode, 0, (size_t)((size * size + 7) / 8 + 1) * sizeof(qrcode[0]));
    qrcode[0] = (uint8_t)size;
    
    // Fill horizontal and vertical timing patterns
    for (int i = 7; i < size - 7; i++) {
        setModule(qrcode, 6, i, i % 2 == 0);
        setModule(qrcode, i, 6, i % 2 == 0);
    }
    
    // Draw 3 finder patterns
    for (int dy = -4; dy <= 4; dy++) {
        for (int dx = -4; dx <= 4; dx++) {
            int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
            bool isDark = dist != 2 && dist != 4;
            setModuleBounded(qrcode, 3 + dx, 3 + dy, isDark);
            setModuleBounded(qrcode, size - 4 + dx, 3 + dy, isDark);
            setModuleBounded(qrcode, 3 + dx, size - 4 + dy, isDark);
        }
    }
    
    // Draw alignment patterns
    int alignPos[7];
    int numAlign = getAlignmentPatternPositions(version, alignPos);
    for (int i = 0; i < numAlign; i++) {
        for (int j = 0; j < numAlign; j++) {
            if ((i == 0 && j == 0) || (i == 0 && j == numAlign - 1) || (i == numAlign - 1 && j == 0))
                continue;
            for (int dy = -2; dy <= 2; dy++) {
                for (int dx = -2; dx <= 2; dx++) {
                    int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
                    setModule(qrcode, alignPos[i] + dx, alignPos[j] + dy, dist != 1);
                }
            }
        }
    }
    
    // Draw dark module
    setModule(qrcode, 8, size - 8, true);
}

static bool getFunctionModule(int version, int x, int y) {
    int size = version * 4 + 17;
    // 3 finder patterns + separators
    if (x < 9 && y < 9) return true;
    if (x >= size - 8 && y < 9) return true;
    if (x < 9 && y >= size - 8) return true;
    // Timing patterns
    if (x == 6 || y == 6) return true;
    /* Format information sits in column 8 beside the top-left and bottom-left
     * finders, in row 8 beside the top-left and top-right finders, and in the
     * dark module at (8, size - 8). The middle stretches of row 8 and column 8
     * are ordinary data modules: claiming the whole row and column, as this
     * did, stole 8 * version modules from the codewords and left
     * drawCodewords unable to place its last bits. */
    if (x == 8 && (y <= 8 || y >= size - 8)) return true;
    if (y == 8 && (x <= 8 || x >= size - 8)) return true;
    // Version info
    if (version >= 7) {
        if (x < 6 && y >= size - 11) return true;
        if (x >= size - 11 && y < 6) return true;
    }
    // Alignment patterns
    int alignPos[7];
    int numAlign = getAlignmentPatternPositions(version, alignPos);
    for (int i = 0; i < numAlign; i++) {
        for (int j = 0; j < numAlign; j++) {
            if ((i == 0 && j == 0) || (i == 0 && j == numAlign - 1) || (i == numAlign - 1 && j == 0))
                continue;
            if (abs(x - alignPos[i]) <= 2 && abs(y - alignPos[j]) <= 2)
                return true;
        }
    }
    return false;
}

static void drawFormatBits(enum qrcodegen_Ecc ecl, enum qrcodegen_Mask mask, uint8_t qrcode[]) {
    int size = qrcode[0];
    int eccBits = (ecl == qrcodegen_Ecc_LOW ? 1 : (ecl == qrcodegen_Ecc_MEDIUM ? 0 : (ecl == qrcodegen_Ecc_QUARTILE ? 3 : 2)));
    int data = (eccBits << 3) | (int)mask;
    int rem = data;
    for (int i = 0; i < 10; i++)
        rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    int bits = ((data << 10) | rem) ^ 0x5412;
    
    // Draw first copy
    for (int i = 0; i <= 5; i++)
        setModule(qrcode, 8, i, getBit(bits, i));
    setModule(qrcode, 8, 7, getBit(bits, 6));
    setModule(qrcode, 8, 8, getBit(bits, 7));
    setModule(qrcode, 7, 8, getBit(bits, 8));
    for (int i = 9; i < 15; i++)
        setModule(qrcode, 14 - i, 8, getBit(bits, i));
        
    // Draw second copy
    for (int i = 0; i < 8; i++)
        setModule(qrcode, size - 1 - i, 8, getBit(bits, i));
    for (int i = 8; i < 15; i++)
        setModule(qrcode, 8, size - 15 + i, getBit(bits, i));
}

static void drawCodewords(int version, const uint8_t data[], int dataLen, uint8_t qrcode[]) {
    int size = qrcode[0];
    int i = 0; // Bit index in data
    
    // Traverse two columns at a time
    for (int right = size - 1; right >= 1; right -= 2) {
        if (right == 6)
            right = 5;
        for (int vert = 0; vert < size; vert++) {
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                bool upward = ((right + 1) & 2) == 0;
                int y = upward ? size - 1 - vert : vert;
                if (!getFunctionModule(version, x, y) && i < dataLen * 8) {
                    bool isDark = getBit(data[i >> 3], 7 - (i & 7));
                    setModule(qrcode, x, y, isDark);
                    i++;
                }
            }
        }
    }
    assert(i == dataLen * 8);
}

static void applyMask(int version, enum qrcodegen_Mask mask, uint8_t qrcode[]) {
    int size = qrcode[0];
    for (int y = 0; y < size; y++) {
        for (int x = 0; x < size; x++) {
            if (getFunctionModule(version, x, y))
                continue;
            bool invert = false;
            switch (mask) {
                case qrcodegen_Mask_0: invert = (x + y) % 2 == 0; break;
                case qrcodegen_Mask_1: invert = y % 2 == 0; break;
                case qrcodegen_Mask_2: invert = x % 3 == 0; break;
                case qrcodegen_Mask_3: invert = (x + y) % 3 == 0; break;
                case qrcodegen_Mask_4: invert = (x / 3 + y / 2) % 2 == 0; break;
                case qrcodegen_Mask_5: invert = (x * y) % 2 + (x * y) % 3 == 0; break;
                case qrcodegen_Mask_6: invert = ((x * y) % 2 + (x * y) % 3) % 2 == 0; break;
                case qrcodegen_Mask_7: invert = ((x + y) % 2 + (x * y) % 3) % 2 == 0; break;
                default: assert(false);
            }
            if (invert) {
                bool val = qrcodegen_getModule(qrcode, x, y);
                setModule(qrcode, x, y, !val);
            }
        }
    }
}

static long getPenaltyScore(const uint8_t qrcode[]) {
    int size = qrcode[0];
    long result = 0;
    
    // Adjacent modules in row/column in same color
    for (int y = 0; y < size; y++) {
        bool runColor = false;
        int runX = 0;
        for (int x = 0; x < size; x++) {
            bool color = qrcodegen_getModule(qrcode, x, y);
            if (color == runColor) {
                runX++;
                if (runX == 5)
                    result += 3;
                else if (runX > 5)
                    result += 1;
            } else {
                runColor = color;
                runX = 1;
            }
        }
    }
    for (int x = 0; x < size; x++) {
        bool runColor = false;
        int runY = 0;
        for (int y = 0; y < size; y++) {
            bool color = qrcodegen_getModule(qrcode, x, y);
            if (color == runColor) {
                runY++;
                if (runY == 5)
                    result += 3;
                else if (runY > 5)
                    result += 1;
            } else {
                runColor = color;
                runY = 1;
            }
        }
    }
    
    // 2x2 blocks of same color
    for (int y = 0; y < size - 1; y++) {
        for (int x = 0; x < size - 1; x++) {
            bool color = qrcodegen_getModule(qrcode, x, y);
            if (color == qrcodegen_getModule(qrcode, x + 1, y) &&
                color == qrcodegen_getModule(qrcode, x, y + 1) &&
                color == qrcodegen_getModule(qrcode, x + 1, y + 1))
                result += 3;
        }
    }
    
    return result;
}

bool qrcodegen_encodeText(const char *text, uint8_t tempBuffer[], uint8_t qrcode[],
        enum qrcodegen_Ecc ecl, int minVersion, int maxVersion, enum qrcodegen_Mask mask, bool boostEcl) {
    assert(text != NULL && tempBuffer != NULL && qrcode != NULL);
    /* This encoder always emits at the requested error correction level. The
     * upstream "boost" optimisation is deliberately not implemented: the node
     * displays size their QR window around a fixed ECC level, so silently
     * raising it would change nothing they can use. */
    (void)boostEcl;
    /* Versions 7 and up carry two 6x3 version information blocks that this
     * encoder never draws, so a matrix that large would be unreadable. Refuse
     * instead of handing the gateway camera a QR it can never decode. */
    if (minVersion > QRCODEGEN_MAX_SUPPORTED_VERSION)
        return false;
    if (maxVersion > QRCODEGEN_MAX_SUPPORTED_VERSION)
        maxVersion = QRCODEGEN_MAX_SUPPORTED_VERSION;
    if (minVersion > maxVersion)
        return false;
    size_t textLen = strlen(text);
    
    // Determine mode: check if all characters are in alphanumeric charset
    bool isAlphanumeric = true;
    for (size_t i = 0; i < textLen; i++) {
        if (strchr(ALPHANUMERIC_CHARSET, text[i]) == NULL) {
            isAlphanumeric = false;
            break;
        }
    }
    
    // Find minimum version that fits
    int version = minVersion;
    int dataCapacityBits = 0;
    while (true) {
        dataCapacityBits = getNumDataCodewords(version, ecl) * 8;
        int charCountBits = isAlphanumeric ? (version <= 9 ? 9 : (version <= 26 ? 11 : 13)) :
                                             (version <= 9 ? 8 : 16);
        int bitLen = 4 + charCountBits; // Mode + character count
        if (isAlphanumeric)
            bitLen += (int)(textLen / 2) * 11 + (textLen % 2 == 1 ? 6 : 0);
        else
            bitLen += (int)textLen * 8;
            
        if (bitLen <= dataCapacityBits)
            break;
        if (version >= maxVersion)
            return false; // Does not fit
        version++;
    }
    
    // Encode data into tempBuffer
    memset(tempBuffer, 0, (size_t)getNumDataCodewords(version, ecl));
    int bitLen = 0;
    
    if (isAlphanumeric) {
        appendBitsToBuffer(0x02, 4, tempBuffer, &bitLen); // Mode: Alphanumeric
        int charCountBits = (version <= 9 ? 9 : (version <= 26 ? 11 : 13));
        appendBitsToBuffer((uint32_t)textLen, charCountBits, tempBuffer, &bitLen);
        for (size_t i = 0; i < textLen; ) {
            if (i + 1 < textLen) {
                int val1 = (int)(strchr(ALPHANUMERIC_CHARSET, text[i]) - ALPHANUMERIC_CHARSET);
                int val2 = (int)(strchr(ALPHANUMERIC_CHARSET, text[i + 1]) - ALPHANUMERIC_CHARSET);
                appendBitsToBuffer((uint32_t)(val1 * 45 + val2), 11, tempBuffer, &bitLen);
                i += 2;
            } else {
                int val1 = (int)(strchr(ALPHANUMERIC_CHARSET, text[i]) - ALPHANUMERIC_CHARSET);
                appendBitsToBuffer((uint32_t)val1, 6, tempBuffer, &bitLen);
                i += 1;
            }
        }
    } else {
        appendBitsToBuffer(0x04, 4, tempBuffer, &bitLen); // Mode: Byte
        int charCountBits = (version <= 9 ? 8 : 16);
        appendBitsToBuffer((uint32_t)textLen, charCountBits, tempBuffer, &bitLen);
        for (size_t i = 0; i < textLen; i++)
            appendBitsToBuffer((uint8_t)text[i], 8, tempBuffer, &bitLen);
    }
    
    // Add terminator
    int terminatorBits = dataCapacityBits - bitLen;
    if (terminatorBits > 4) terminatorBits = 4;
    appendBitsToBuffer(0, terminatorBits, tempBuffer, &bitLen);
    
    // Pad with 0s to byte boundary
    appendBitsToBuffer(0, (8 - (bitLen % 8)) % 8, tempBuffer, &bitLen);
    
    // Pad with alternating bytes 0xEC and 0x11
    int padByte = 0xEC;
    while (bitLen < dataCapacityBits) {
        appendBitsToBuffer((uint32_t)padByte, 8, tempBuffer, &bitLen);
        padByte ^= 0xEC ^ 0x11;
    }
    
    // Error correction computation & interleaving
    int numBlocks = NUM_ERROR_CORRECTION_BLOCKS[(int)ecl][version];
    int blockEccLen = ECC_CODEWORDS_PER_BLOCK[(int)ecl][version];
    int rawCodewords = getNumRawDataModules(version) / 8;
    int dataLen = getNumDataCodewords(version, ecl);
    int shortBlockDataLen = dataLen / numBlocks;
    int numShortBlocks = numBlocks - dataLen % numBlocks;
    
    uint8_t divisor[256];
    reedSolomonComputeDivisor(blockEccLen, divisor);
    
    // Final interleaved codewords
    if (rawCodewords > QRCODEGEN_MAX_RAW_CODEWORDS)
        return false; // unreachable under the version cap; fail closed anyway
    uint8_t finalCodewords[QRCODEGEN_MAX_RAW_CODEWORDS];
    int finalIdx = 0;
    
    // Interleave data codewords
    for (int i = 0; i < shortBlockDataLen + 1; i++) {
        for (int b = 0; b < numBlocks; b++) {
            if (i == shortBlockDataLen && b < numShortBlocks)
                continue;
            int offset = (b < numShortBlocks ? b * shortBlockDataLen : numShortBlocks * shortBlockDataLen + (b - numShortBlocks) * (shortBlockDataLen + 1)) + i;
            finalCodewords[finalIdx++] = tempBuffer[offset];
        }
    }
    
    // Interleave ECC codewords
    for (int i = 0; i < blockEccLen; i++) {
        for (int b = 0; b < numBlocks; b++) {
            int blockOffset = (b < numShortBlocks ? b * shortBlockDataLen : numShortBlocks * shortBlockDataLen + (b - numShortBlocks) * (shortBlockDataLen + 1));
            int blockLen = (b < numShortBlocks ? shortBlockDataLen : shortBlockDataLen + 1);
            uint8_t remainder[256];
            reedSolomonComputeRemainder(&tempBuffer[blockOffset], blockLen, divisor, blockEccLen, remainder);
            finalCodewords[finalIdx++] = remainder[i];
        }
    }
    assert(finalIdx == rawCodewords);
    
    // Initialize QR Code matrix with function patterns
    initializeFunctionModules(version, qrcode);
    drawCodewords(version, finalCodewords, rawCodewords, qrcode);
    
    // Select best mask or use requested mask
    enum qrcodegen_Mask bestMask = mask;
    if (mask == qrcodegen_Mask_AUTO) {
        long minPenalty = LONG_MAX;
        for (int m = 0; m < 8; m++) {
            uint8_t trialQr[qrcodegen_BUFFER_LEN_FOR_VERSION(QRCODEGEN_MAX_SUPPORTED_VERSION)];
            memcpy(trialQr, qrcode, (size_t)((qrcode[0] * qrcode[0] + 7) / 8 + 1));
            applyMask(version, (enum qrcodegen_Mask)m, trialQr);
            drawFormatBits(ecl, (enum qrcodegen_Mask)m, trialQr);
            long penalty = getPenaltyScore(trialQr);
            if (penalty < minPenalty) {
                minPenalty = penalty;
                bestMask = (enum qrcodegen_Mask)m;
            }
        }
    }
    
    applyMask(version, bestMask, qrcode);
    drawFormatBits(ecl, bestMask, qrcode);
    
    return true;
}
