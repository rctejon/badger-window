/* FNV-1a for the fake game, written apart from ../protocol.c so that one checks the other. */
unsigned long long fnv1a(const unsigned char *p, unsigned long n);
unsigned long long fnv1a(const unsigned char *p, unsigned long n) {
    unsigned long long h = 0;
    const unsigned part[4] = {0xcbf2, 0x9ce4, 0x8422, 0x2325};
    for (int i = 0; i < 4; i++) h = h * 65536u + part[i];
    while (n-- > 0) {
        h ^= *p++;
        /* times 2^40 + 2^8 + 0xb3 */
        h = (h << 40) + (h << 8) + h * 0xb3u;
    }
    return h;
}
