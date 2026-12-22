/* Minimal MD5 (RFC 1321), public domain implementation for lacd. */
#ifndef LACD_MD5_H
#define LACD_MD5_H
#include <stdint.h>
#include <stddef.h>
typedef struct { uint32_t s[4]; uint64_t n; uint8_t b[64]; } MD5_CTX;
void MD5Init(MD5_CTX *c);
void MD5Update(MD5_CTX *c, const void *data, size_t len);
void MD5Final(uint8_t out[16], MD5_CTX *c);
#endif
