// SPDX-License-Identifier: GPL-2.0-or-later
struct PatchSlice {
    u16 x0, y0, x1, y1;
    std::span<const u8> px;
};

Bytes PatchAtlas(std::span<const u8> base, u32 w, u32 h, u32 mips, std::span<const PatchSlice> patches, bool bc3) {
    Bytes out(base.begin(), base.end());
    if (out.size() != ExpectedBlockBytes(w, h, mips, bc3)) return {};
    const size_t ch = bc3 ? 4 : 3, blk_bytes = bc3 ? 16 : 8;
    for (const PatchSlice& p : patches) {
        if (p.x0 >= p.x1 || p.y0 >= p.y1 || p.x1 > w || p.y1 > h || p.px.size() != size_t(p.x1 - p.x0) * (p.y1 - p.y0) * ch)
            continue;
        Bytes cur(p.px.begin(), p.px.end());
        size_t mip_off = 0;
        u32 lw = w, lh = h;
        for (u32 level = 0; level < mips; ++level) {
            const u32 lx0 = p.x0 >> level, ly0 = p.y0 >> level;
            const u32 lx1 = std::max(lx0 + 1, u32(p.x1 >> level)), ly1 = std::max(ly0 + 1, u32(p.y1 >> level));
            const u32 pw = lx1 - lx0, ph = ly1 - ly0;
            const u32 bw = std::max(1u, (lw + 3) / 4), bh = std::max(1u, (lh + 3) / 4);
            for (u32 by = ly0 / 4; by <= (ly1 - 1) / 4; ++by)
                for (u32 bx = lx0 / 4; bx <= (lx1 - 1) / 4; ++bx) {
                    u8* blk = out.data() + mip_off + (size_t(by) * bw + bx) * blk_bytes;
                    if (bc3) {
                        u8 texels[16][4];
                        DecodeBc3Block(blk, texels);
                        for (int i = 0; i < 16; ++i) {
                            const u32 gx = bx * 4 + i % 4, gy = by * 4 + i / 4;
                            if (gx >= lx0 && gx < lx1 && gy >= ly0 && gy < ly1)
                                std::memcpy(texels[i], &cur[(size_t(gy - ly0) * pw + (gx - lx0)) * 4], 4);
                        }
                        EncodeBc3Block(texels, blk);
                    } else {
                        u8 texels[16][3];
                        DecodeBc1Block(blk, texels);
                        for (int i = 0; i < 16; ++i) {
                            const u32 gx = bx * 4 + i % 4, gy = by * 4 + i / 4;
                            if (gx >= lx0 && gx < lx1 && gy >= ly0 && gy < ly1)
                                std::memcpy(texels[i], &cur[(size_t(gy - ly0) * pw + (gx - lx0)) * 3], 3);
                        }
                        EncodeBc1Block(texels, blk);
                    }
                }
            if (level + 1 < mips) {
                const u32 nx0 = p.x0 >> (level + 1), ny0 = p.y0 >> (level + 1);
                const u32 nx1 = std::max(nx0 + 1, u32(p.x1 >> (level + 1))), ny1 = std::max(ny0 + 1, u32(p.y1 >> (level + 1)));
                const u32 nw = nx1 - nx0, nh = ny1 - ny0;
                Bytes next(size_t(nw) * nh * ch);
                for (u32 y = 0; y < nh; ++y)
                    for (u32 x = 0; x < nw; ++x) {
                        const u32 sx0 = std::min((nx0 + x) * 2 - lx0, pw - 1), sx1 = std::min(sx0 + 1, pw - 1);
                        const u32 sy0 = std::min((ny0 + y) * 2 - ly0, ph - 1), sy1 = std::min(sy0 + 1, ph - 1);
                        for (size_t k = 0; k < ch; ++k) {
                            const int s = cur[(size_t(sy0) * pw + sx0) * ch + k] + cur[(size_t(sy0) * pw + sx1) * ch + k] +
                                          cur[(size_t(sy1) * pw + sx0) * ch + k] + cur[(size_t(sy1) * pw + sx1) * ch + k];
                            next[(size_t(y) * nw + x) * ch + k] = u8((s + 2) / 4);
                        }
                    }
                cur = std::move(next);
            }
            mip_off += size_t(bw) * bh * blk_bytes, lw = std::max(1u, lw / 2), lh = std::max(1u, lh / 2);
        }
    }
    return out;
}

Bytes DecodeAtlasCrop(std::span<const u8> base, u32 w, bool bc3, u16 x0, u16 y0, u16 x1, u16 y1) {
    const size_t ch = bc3 ? 4 : 3, blk_bytes = bc3 ? 16 : 8;
    const u32 pw = x1 - x0, ph = y1 - y0, bw = std::max(1u, (w + 3) / 4);
    Bytes out(size_t(pw) * ph * ch);
    for (u32 by = y0 / 4; by <= (y1 - 1) / 4; ++by)
        for (u32 bx = x0 / 4; bx <= (x1 - 1) / 4; ++bx) {
            const u8* blk = base.data() + (size_t(by) * bw + bx) * blk_bytes;
            if (bc3) {
                u8 texels[16][4];
                DecodeBc3Block(blk, texels);
                for (int i = 0; i < 16; ++i) {
                    const u32 gx = bx * 4 + i % 4, gy = by * 4 + i / 4;
                    if (gx >= x0 && gx < x1 && gy >= y0 && gy < y1)
                        std::memcpy(&out[(size_t(gy - y0) * pw + (gx - x0)) * 4], texels[i], 4);
                }
            } else {
                u8 texels[16][3];
                DecodeBc1Block(blk, texels);
                for (int i = 0; i < 16; ++i) {
                    const u32 gx = bx * 4 + i % 4, gy = by * 4 + i / 4;
                    if (gx >= x0 && gx < x1 && gy >= y0 && gy < y1)
                        std::memcpy(&out[(size_t(gy - y0) * pw + (gx - x0)) * 3], texels[i], 3);
                }
            }
        }
    return out;
}
