// SPDX-License-Identifier: GPL-2.0-or-later
u16 To565(const u8* c) {
    const int r = (c[0] * 31 + 127) / 255, b = (c[2] * 31 + 127) / 255;
    const int g = (c[0] == c[1] && c[1] == c[2]) ? std::min(63, r * 2) : (c[1] * 63 + 127) / 255;
    return u16(r << 11 | g << 5 | b);
}

} // namespace

u32 ExpectedBlockBytes(u32 w, u32 h, u32 mips, bool bc3) {
    const u32 block_bytes = bc3 ? 16u : 8u;
    u32 total = 0;
    for (u32 level = 0; level < mips; ++level)
        total += block_bytes * std::max(1u, ((w >> level) + 3) / 4) * std::max(1u, ((h >> level) + 3) / 4);
    return total;
}

namespace {
void DecodeBc1Block(const u8* in, u8 (&texels)[16][3], bool bc3_color = false) {
    u16 c0, c1;
    u32 cbits;
    std::memcpy(&c0, in, 2), std::memcpy(&c1, in + 2, 2), std::memcpy(&cbits, in + 4, 4);
    const auto expand = [](u16 c, int i) { return i == 0 ? (c >> 11) * 255 / 31 : i == 1 ? (c >> 5 & 63) * 255 / 63 : (c & 31) * 255 / 31; };
    u8 cpal[4][3]{};
    for (int k = 0; k < 3; ++k) {
        cpal[0][k] = u8(expand(c0, k)), cpal[1][k] = u8(expand(c1, k));
        if (bc3_color || c0 > c1) {
            cpal[2][k] = u8((2 * cpal[0][k] + cpal[1][k] + 1) / 3), cpal[3][k] = u8((cpal[0][k] + 2 * cpal[1][k] + 1) / 3);
        } else {
            cpal[2][k] = u8((cpal[0][k] + cpal[1][k]) / 2);
        }
    }
    for (int i = 0; i < 16; ++i) std::memcpy(texels[i], cpal[cbits >> (2 * i) & 3], 3);
}

void DecodeBc3Block(const u8* in, u8 (&texels)[16][4]) {
    const u8 a0 = in[0], a1 = in[1];
    u8 apal[8]{a0, a1};
    if (a0 > a1) {
        for (int i = 1; i < 7; ++i) apal[i + 1] = u8(((7 - i) * a0 + i * a1 + 3) / 7);
    } else {
        for (int i = 1; i < 5; ++i) apal[i + 1] = u8(((5 - i) * a0 + i * a1 + 2) / 5);
        apal[6] = 0, apal[7] = 255;
    }
    u64 abits = 0;
    std::memcpy(&abits, in + 2, 6);
    u8 rgb[16][3];
    DecodeBc1Block(in + 8, rgb, true);
    for (int i = 0; i < 16; ++i) {
        std::memcpy(texels[i], rgb[i], 3);
        texels[i][3] = apal[abits >> (3 * i) & 7];
    }
}

// One 4x4 block: the darkest and brightest texels as endpoints (the legends are two colors and their blend).
} // namespace

void EncodeBc1Block(const u8 (&texels)[16][3], u8* out) {
    int lo = 0, hi = 0;
    const auto luma = [&](int i) { return texels[i][0] * 299 + texels[i][1] * 587 + texels[i][2] * 114; };
    for (int i = 1; i < 16; ++i) lo = luma(i) < luma(lo) ? i : lo, hi = luma(i) > luma(hi) ? i : hi;
    u16 c0 = To565(texels[hi]), c1 = To565(texels[lo]);
    u32 bits = 0;
    if (c0 != c1) {
        if (c0 < c1) std::swap(c0, c1);
        const auto expand = [](u16 c, int i) { return i == 0 ? (c >> 11) * 255 / 31 : i == 1 ? (c >> 5 & 63) * 255 / 63 : (c & 31) * 255 / 31; };
        int palette[4][3];
        for (int k = 0; k < 3; ++k) {
            palette[0][k] = expand(c0, k), palette[1][k] = expand(c1, k);
            palette[2][k] = (2 * palette[0][k] + palette[1][k]) / 3, palette[3][k] = (palette[0][k] + 2 * palette[1][k]) / 3;
        }
        for (int i = 0; i < 16; ++i) {
            int best = 0, best_d = 1 << 30;
            for (int p = 0; p < 4; ++p) {
                int d = 0;
                for (int k = 0; k < 3; ++k) d += (texels[i][k] - palette[p][k]) * (texels[i][k] - palette[p][k]);
                if (d < best_d) best_d = d, best = p;
            }
            bits |= u32(best) << (2 * i);
        }
    }
    std::memcpy(out, &c0, 2), std::memcpy(out + 2, &c1, 2), std::memcpy(out + 4, &bits, 4);
}

void EncodeBc3Block(const u8 (&texels)[16][4], u8* out) {
    u8 lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) lo = std::min(lo, texels[i][3]), hi = std::max(hi, texels[i][3]);
    out[0] = hi, out[1] = lo;
    u64 bits = 0;
    if (hi != lo) {
        u8 palette[8]{hi, lo};
        for (int p = 1; p < 7; ++p) palette[p + 1] = u8(((7 - p) * hi + p * lo + 3) / 7);
        for (int i = 0; i < 16; ++i) {
            int best = 0, best_d = 256;
            for (int p = 0; p < 8; ++p)
                if (const int d = std::abs(int(texels[i][3]) - palette[p]); d < best_d) best_d = d, best = p;
            bits |= u64(best) << (3 * i);
        }
    }
    std::memcpy(out + 2, &bits, 6);
    u8 rgb[16][3];
    for (int i = 0; i < 16; ++i) std::memcpy(rgb[i], texels[i], 3);
    EncodeBc1Block(rgb, out + 8);
}
