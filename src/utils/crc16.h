/** @file crc16.h — checksum of stored data: CRC-16/CCITT-FALSE. Data in several pieces: pass the result of the last one on. */
#ifndef CRC16_H
#define CRC16_H

#include <stddef.h>
#include <stdint.h>

inline uint16_t blobCrc(const uint8_t* b, size_t len, uint16_t crc = 0xFFFF) {
    while (len--) {
        crc ^= (uint16_t)(*b++ << 8);
        for (int k = 0; k < 8; k++) crc = (uint16_t)((crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1);
    }
    return crc;
}

#endif // CRC16_H
