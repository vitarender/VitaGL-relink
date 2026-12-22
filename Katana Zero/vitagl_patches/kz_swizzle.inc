/*
 * Katana ZERO: big RGBA texture pages kept in the GPU's swizzled layout.
 *
 * tools/build_vitagl.py includes this file into vitaGL's utils/gpu_utils.c
 * (after shared.h, so the texture struct, the allocators and texture_slots
 * are known) and adds calls to it in gpu_alloc_texture, gpu_alloc_mipmaps,
 * _glTexSubImage2D, vglGetTexDataPointer and _glFramebufferTexture2D.
 *
 * Why: vitaGL keeps every uncompressed texture linear (row after row). In
 * per-draw GPU captures of Katana ZERO the fragment units waited on texture
 * reads 81-97% of the time while drawing big parts of 2048x2048 pages; one
 * row of such a page is 8 KiB away from the next. In the swizzled layout,
 * texels that are close on screen are close in memory.
 *
 * Layout of SCE_GXM_TEXTURE_SWIZZLED (as Vita3K decodes it,
 * vita3k/renderer/src/texture/format.cpp encode_morton, and as vitaGL's own
 * dxt_compress orders compressed blocks): for a w x h texture (powers of
 * two), s = min(w, h), k = log2(s), texel (x, y) is texel number
 *   ((x >> k) | (y >> k)) << 2k  |  interleave(x mod s, y mod s)
 * where interleave puts bit i of y at bit 2i and bit i of x at bit 2i + 1.
 *
 * Which textures: glTexImage2D level 0 with data, GL_RGBA/GL_UNSIGNED_BYTE
 * into GL_RGBA (vitaGL's fast store, U8U8U8U8_ABGR), both sides powers of two
 * and at least vglKzSetSwizzle's size, and not attached to a framebuffer.
 * Everything else stays as vitaGL makes it. The descriptor is
 * vglInitLinearTexture's with the swizzled type and log2 sizes, and the GL
 * sampler state goes into it the same way, so the GPU samples the same texel
 * values from either layout.
 *
 * Every vitaGL path that reads or writes a texture's memory row by row (a
 * sub-image update, mipmap generation, attaching the texture to a
 * framebuffer, vglGetTexDataPointer) first turns such a texture back into a
 * linear one (vgl_kz_unswizzle). The swizzled memory is then freed the way
 * vitaGL frees replaced texture memory: once frames that used it are done.
 */
#include <arm_neon.h>

static uint32_t kz_swz_min;  /* smallest side that is swizzled; 0: off */
static int kz_swz_check_all; /* compare every texel after each upload (yyl.cfg selfCheck) */
static int kz_swz_paused;    /* the A/B picture test: new uploads stay linear */
static int kz_swz_dead;      /* a check failed: nothing is swizzled any more */
static uint32_t kz_swz_uploads, kz_swz_kib, kz_swz_us, kz_swz_check_us, kz_swz_full_checks, kz_swz_check_fail;
static uint32_t kz_swz_back[5], kz_swz_back_fail, kz_swz_again; /* back[]: by vgl_kz_unswizzle's why */
static char kz_swz_note[160];
static uint32_t kz_res_upload[TEXTURES_NUM]; /* frame each swizzled page was uploaded (residency) */

static inline uint32_t kz_part1by1(uint32_t x) {
	x &= 0x0000ffff;
	x = (x | (x << 8)) & 0x00ff00ff;
	x = (x | (x << 4)) & 0x0f0f0f0f;
	x = (x | (x << 2)) & 0x33333333;
	x = (x | (x << 1)) & 0x55555555;
	return x;
}

/* The checks' reference, written bit by bit and apart from the copy loops:
 * texel number of (x, y), and (x, y) of texel number i. */
static uint32_t kz_swz_index(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
	uint32_t s = w < h ? w : h, k = 31 - __builtin_clz(s), i = ((x >> k) | (y >> k)) << (2 * k);
	for (uint32_t b = 0; b < k; b++)
		i |= ((y >> b) & 1) << (2 * b) | ((x >> b) & 1) << (2 * b + 1);
	return i;
}

static void kz_swz_xy(uint32_t i, uint32_t w, uint32_t h, uint32_t *x, uint32_t *y) {
	uint32_t s = w < h ? w : h, k = 31 - __builtin_clz(s), xx = 0, yy = 0, hi = (i >> (2 * k)) << k;
	for (uint32_t b = 0; b < k; b++) {
		yy |= ((i >> (2 * b)) & 1) << b;
		xx |= ((i >> (2 * b + 1)) & 1) << b;
	}
	if (w > h)
		xx |= hi;
	else
		yy |= hi;
	*x = xx;
	*y = yy;
}

/* The copy loops go over 4x4 texel blocks row of blocks by row of blocks,
 * so the rows side is read (or written) front to back; each block is 16
 * texels in a row on the swizzled side. With k = log2(s / 4), block (bx, by)
 * is block number kz_block_x[bx] | kz_block_y(by): the interleaved low k
 * bits of both, and above them the high bits of the longer side. Inside a
 * block the 16 texels are (x,y) = (0,0) (0,1) (1,0) (1,1), (0,2) (0,3)
 * (1,2) (1,3), (2,0) (2,1) (3,0) (3,1), (2,2) (2,3) (3,2) (3,3): row 0
 * zipped with row 1, then rows 2 and 3. (A first version went in swizzled
 * order and read rows 8 KiB apart on 2048-wide pages: 146-194 ms per
 * 2048x2048 upload on a Vita, against 55-87 ms for vitaGL's row copy.) */
static uint32_t kz_block_x[1024]; /* GXM's widest texture: 4096 texels */

static uint32_t kz_blocks(uint32_t w, uint32_t h) {
	uint32_t s = w < h ? w : h, k = 31 - __builtin_clz(s / 4), low = (1u << k) - 1;
	for (uint32_t bx = 0; bx < w / 4; bx++)
		kz_block_x[bx] = ((bx >> k) << (2 * k)) | (kz_part1by1(bx & low) << 1);
	return k;
}

static inline uint32_t kz_block_y(uint32_t by, uint32_t k) {
	return ((by >> k) << (2 * k)) | kz_part1by1(by & ((1u << k) - 1));
}

/* rows of w texels to swizzled; w, h powers of two, at least 4 */
static void kz_swizzle32(uint32_t *dst, const uint32_t *src, uint32_t w, uint32_t h) {
	uint32_t k = kz_blocks(w, h);
	for (uint32_t by = 0; by < h / 4; by++) {
		uint32_t yb = kz_block_y(by, k);
		const uint32_t *p = src + by * 4 * w;
		for (uint32_t bx = 0; bx < w / 4; bx++, p += 4) {
			uint32_t *d = dst + (kz_block_x[bx] | yb) * 16;
			uint32x4x2_t a = vzipq_u32(vld1q_u32(p), vld1q_u32(p + w));
			uint32x4x2_t b = vzipq_u32(vld1q_u32(p + 2 * w), vld1q_u32(p + 3 * w));
			vst1q_u32(d, a.val[0]);
			vst1q_u32(d + 4, b.val[0]);
			vst1q_u32(d + 8, a.val[1]);
			vst1q_u32(d + 12, b.val[1]);
		}
	}
}

/* the reverse: swizzled to rows of w texels */
static void kz_unswizzle32(uint32_t *dst, const uint32_t *src, uint32_t w, uint32_t h) {
	uint32_t k = kz_blocks(w, h);
	for (uint32_t by = 0; by < h / 4; by++) {
		uint32_t yb = kz_block_y(by, k);
		uint32_t *p = dst + by * 4 * w;
		for (uint32_t bx = 0; bx < w / 4; bx++, p += 4) {
			const uint32_t *s = src + (kz_block_x[bx] | yb) * 16;
			uint32x4x2_t a = vuzpq_u32(vld1q_u32(s), vld1q_u32(s + 8));
			uint32x4x2_t b = vuzpq_u32(vld1q_u32(s + 4), vld1q_u32(s + 12));
			vst1q_u32(p, a.val[0]);
			vst1q_u32(p + w, a.val[1]);
			vst1q_u32(p + 2 * w, b.val[0]);
			vst1q_u32(p + 3 * w, b.val[1]);
		}
	}
}

/* 1 when swz holds lin's texels where kz_swz_index puts them: the four
 * corners and 64 spread texels */
static int kz_swz_check(const uint32_t *swz, const uint32_t *lin, uint32_t w, uint32_t h) {
	uint32_t r = 0x9e3779b9u ^ (w * 31 + h);
	for (int i = 0; i < 68; i++) {
		uint32_t x, y;
		if (i < 4) {
			x = i & 1 ? w - 1 : 0;
			y = i & 2 ? h - 1 : 0;
		} else {
			r = r * 1664525u + 1013904223u;
			x = (r >> 8) & (w - 1);
			r = r * 1664525u + 1013904223u;
			y = (r >> 8) & (h - 1);
		}
		if (swz[kz_swz_index(x, y, w, h)] != lin[y * w + x])
			return 0;
	}
	return 1;
}

/* every texel, in stored order: the texture memory is read in 4 KiB pieces
 * (one memcpy each), each texel compared with the linear texel kz_swz_xy
 * names */
static int kz_swz_check_full(const uint32_t *swz, const uint32_t *lin, uint32_t w, uint32_t h) {
	static uint32_t piece[1024];
	for (uint32_t i = 0; i < w * h; i += 1024) {
		uint32_t n = w * h - i < 1024 ? w * h - i : 1024;
		memcpy(piece, swz + i, n * 4);
		for (uint32_t j = 0; j < n; j++) {
			uint32_t x, y;
			kz_swz_xy(i + j, w, h, &x, &y);
			if (piece[j] != lin[y * w + x])
				return 0;
		}
	}
	return 1;
}

/* vglInitLinearTexture's descriptor (gxm_utils.h, one mip level) with the
 * swizzled type (SCE_GXM_TEXTURE_SWIZZLED, 0) and log2 sizes, as
 * vglInitCubeTexture writes them for its power-of-two type */
static void kz_init_swizzled(SceGxmTexture *texture, const void *data, SceGxmTextureFormat fmt, uint32_t w, uint32_t h) {
	SceGxmTextureInternal *t = (SceGxmTextureInternal *)texture;
	t->control_words[0] = 0x3E00090 | (fmt & 0x80000000);
	t->control_words[1] = (31 - __builtin_clz(h)) | ((31 - __builtin_clz(w)) << 16) | (fmt & 0x1F000000);
	t->control_words[2] = (uint32_t)data & 0xFFFFFFFC;
	t->control_words[3] = ((fmt & 0x7000) << 16) | 0x80000000;
}

/* gpu_alloc_texture: GL_TRUE when data went into dst swizzled (the caller
 * then makes a swizzled descriptor); GL_FALSE leaves the upload to vitaGL */
static GLboolean kz_swizzle_upload(void *dst, const void *data, uint32_t w, uint32_t h, SceGxmTextureFormat format,
	GLboolean fast_store, uint8_t src_bpp, texture *tex) {
	if (!kz_swz_min || kz_swz_paused || kz_swz_dead || !data || !fast_store || src_bpp != 4 ||
		format != SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR || tex->ref_counter || (w & (w - 1)) || (h & (h - 1)) ||
		w < kz_swz_min || h < kz_swz_min)
		return GL_FALSE;
	uint64_t t = sceKernelGetProcessTimeWide();
	kz_swizzle32(dst, data, w, h);
	uint64_t t2 = sceKernelGetProcessTimeWide();
	int ok = kz_swz_check(dst, data, w, h);
	if (ok && kz_swz_check_all) {
		ok = kz_swz_check_full(dst, data, w, h);
		kz_swz_full_checks++;
	}
	kz_swz_us += (uint32_t)(t2 - t);
	kz_swz_check_us += (uint32_t)(sceKernelGetProcessTimeWide() - t2);
	if (!ok) {
		kz_swz_check_fail++;
		kz_swz_dead = 1;
		snprintf(kz_swz_note, sizeof(kz_swz_note), "; a %ux%u texture failed its check, nothing is swizzled since", w, h);
		return GL_FALSE;
	}
	static int described;
	if (!described++) {
		/* the system's own descriptor for the same texture, for the log */
		SceGxmTexture own;
		SceGxmTextureInternal *o = (SceGxmTextureInternal *)&own, m;
		int r = sceGxmTextureInitSwizzled(&own, dst, format, w, h, 1);
		kz_init_swizzled((SceGxmTexture *)&m, dst, format, w, h);
		snprintf(kz_swz_note, sizeof(kz_swz_note),
			"; first %ux%u descriptor %08x %08x %08x %08x, sceGxmTextureInitSwizzled (%x) %08x %08x %08x %08x", w, h,
			m.control_words[0], m.control_words[1], m.control_words[2], m.control_words[3], r, o->control_words[0],
			o->control_words[1], o->control_words[2], o->control_words[3]);
	}
	kz_swz_uploads++;
	kz_swz_kib += w * h / 256;
	kz_res_upload[tex - texture_slots] = vgl_framecount;
	return GL_TRUE;
}

/* a texture made by kz_swizzle_upload (or swizzled again by the A/B test) */
static int kz_swz_ours(texture *tex) {
	SceGxmTextureInternal *t = (SceGxmTextureInternal *)&tex->gxm_tex;
	return tex->status == TEX_VALID && tex->data && tex->mip_count == 1 && (t->control_words[1] & 0xE0000000) == 0 &&
		vglGetTexFormat(&tex->gxm_tex) == SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR && vglGetTexData(&tex->gxm_tex) == tex->data;
}

/* new memory for tex (same size and format), keeping the sampler words;
 * keep_used: the texture keeps its last-drawn frame (a residency move: the
 * same picture in other memory), otherwise it counts as not drawn yet (new
 * contents the GPU has not seen) */
static void kz_swz_replace(texture *tex, void *data, int swizzled, uint32_t w, uint32_t h, int keep_used) {
	SceGxmTextureInternal *t = (SceGxmTextureInternal *)&tex->gxm_tex;
	uint32_t word0 = t->control_words[0], word3 = t->control_words[3];
#ifndef TEXTURES_SPEEDHACK
	uint32_t used = tex->last_frame;
#endif
	gpu_free_texture_data(tex); /* the old memory, once the GPU is done with frames that used it */
	if (swizzled)
		kz_init_swizzled(&tex->gxm_tex, data, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, w, h);
	else
		vglInitLinearTexture(&tex->gxm_tex, data, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, w, h, 1);
	/* filters, address modes, mipmap count, LOD bias, gamma: as they were */
	t->control_words[0] = word0;
	t->control_words[3] = word3;
	tex->data = data;
#ifndef TEXTURES_SPEEDHACK
	tex->last_frame = keep_used ? used : OBJ_NOT_USED;
#endif
}

/* Swap-in-place descriptor update preserving sampler state and last_frame without freeing tex->data. */
static void kz_swz_set_data(texture *tex, void *data, uint32_t w, uint32_t h) {
	SceGxmTextureInternal *t = (SceGxmTextureInternal *)&tex->gxm_tex;
	uint32_t word0 = t->control_words[0], word3 = t->control_words[3];
#ifndef TEXTURES_SPEEDHACK
	uint32_t used = tex->last_frame;
#endif
	kz_init_swizzled(&tex->gxm_tex, data, SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR, w, h);
	t->control_words[0] = word0;
	t->control_words[3] = word3;
	tex->data = data;
#ifndef TEXTURES_SPEEDHACK
	tex->last_frame = used;
#endif
}

/* why: 0 the A/B picture test, 1 a sub-image update, 2 mipmaps, 3 a
 * framebuffer attachment, 4 vglGetTexDataPointer. Returns 1 when tex is in
 * rows now (or was never swizzled), 0 when it is still swizzled because there
 * was no memory for the rows: the callers then must not touch it row by row
 * (patches in tools/build_vitagl.py: a sub-image update is written at the
 * swizzled places by vgl_kz_subimage; mipmaps, a framebuffer attachment and
 * vglGetTexDataPointer are refused) */
static uint32_t kz_swz_refused[5], kz_swz_sub_swizzled, kz_swz_sub_lost;

int vgl_kz_unswizzle(texture *tex, int why) {
	if (!kz_swz_ours(tex))
		return 1;
	uint32_t w, h;
	vglGetTexSizes(&tex->gxm_tex, &w, &h);
	uint32_t *lin = gpu_alloc_mapped_for_gpu(w * h * 4);
	if (!lin) {
		kz_swz_back_fail++;
		kz_swz_refused[why]++;
		return 0;
	}
	kz_unswizzle32(lin, tex->data, w, h);
	kz_swz_replace(tex, lin, 0, w, h, 0);
	kz_swz_back[why]++;
	return 1;
}

/* _glTexSubImage2D on a texture vgl_kz_unswizzle could not turn into rows:
 * GL_RGBA/GL_UNSIGNED_BYTE data for level 0 goes texel by texel to the
 * swizzled places, in the memory itself (vitaGL's copy for textures still in
 * use by the GPU needs memory too; frames in flight may show the new texels
 * a frame early). Any other format cannot be converted here and is dropped
 * (counted in the report). */
static int kz_swz_subimage_rect(texture *tex, GLint level, GLint x0, GLint y0, GLsizei w, GLsizei h, GLenum format,
	GLenum type, const GLvoid *pixels) {
	uint32_t tw, th;
	vglGetTexSizes(&tex->gxm_tex, &tw, &th);
	if (level != 0 || format != GL_RGBA || type != GL_UNSIGNED_BYTE || !pixels || x0 < 0 || y0 < 0 || w < 0 || h < 0 ||
		(uint32_t)(x0 + w) > tw || (uint32_t)(y0 + h) > th)
		return 0;
	const uint32_t *src = (const uint32_t *)pixels;
	uint32_t *dst = (uint32_t *)tex->data, stride = unpack_row_len ? unpack_row_len : w;
	for (GLsizei y = 0; y < h; y++)
		for (GLsizei x = 0; x < w; x++)
			dst[kz_swz_index(x0 + x, y0 + y, tw, th)] = src[y * stride + x];
	return 1;
}

void vgl_kz_subimage(texture *tex, GLint level, GLint x0, GLint y0, GLsizei w, GLsizei h, GLenum format, GLenum type,
	const GLvoid *pixels) {
	if (kz_swz_subimage_rect(tex, level, x0, y0, w, h, format, type, pixels))
		kz_swz_sub_swizzled++;
	else
		kz_swz_sub_lost++;
}

/* yyl.cfg swizzleTex (the loader's main.c): smallest side swizzled, 0 off;
 * check_all: compare every texel after each upload */
void vglKzSetSwizzle(uint32_t min_side, int check_all) {
	kz_swz_min = min_side && min_side < 4 ? 4 : min_side;
	kz_swz_check_all = check_all;
}

/* The A/B picture test (the loader's kz_swizzle.c), on the GL thread.
 * to_linear 1: up to max swizzled textures turned linear, and new uploads
 * stay linear; to_linear 0: up to max of the textures turned linear that way
 * swizzled again (those the game has not replaced since), then uploads
 * swizzle again. Returns how many are still to do (-1: no memory now). */
#define KZ_SWZ_AB_MAX 1024
static int kz_ab_n;
static uint16_t kz_ab_slot[KZ_SWZ_AB_MAX];
static void *kz_ab_data[KZ_SWZ_AB_MAX];

int vglKzSwizzleConvert(int to_linear, int max) {
	int done = 0, left = 0;
	if (to_linear) {
		kz_swz_paused = 1;
		for (int i = 1; i < TEXTURES_NUM; i++) {
			texture *tex = &texture_slots[i];
			if (!kz_swz_ours(tex))
				continue;
			if (done >= max) {
				left++;
				continue;
			}
			vgl_kz_unswizzle(tex, 0);
			if (kz_swz_ours(tex))
				return -1;
			if (kz_ab_n < KZ_SWZ_AB_MAX) {
				kz_ab_slot[kz_ab_n] = i;
				kz_ab_data[kz_ab_n++] = tex->data;
			}
			done++;
		}
		return left;
	}
	while (kz_ab_n > 0 && done < max) {
		texture *tex = &texture_slots[kz_ab_slot[kz_ab_n - 1]];
		void *d = kz_ab_data[kz_ab_n - 1];
		SceGxmTextureInternal *t = (SceGxmTextureInternal *)&tex->gxm_tex;
		uint32_t w = 0, h = 0;
		if (tex->status == TEX_VALID && tex->data == d && vglGetTexData(&tex->gxm_tex) == d && tex->mip_count == 1 &&
			!tex->ref_counter && (t->control_words[1] & 0xE0000000) == 0x60000000 &&
			vglGetTexFormat(&tex->gxm_tex) == SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR)
			vglGetTexSizes(&tex->gxm_tex, &w, &h);
		/* the slot may hold another texture by now (deleted and made again at
		 * the same address): only sizes kz_swizzle_upload would take */
		if (w && h && !(w & (w - 1)) && !(h & (h - 1)) && w >= kz_swz_min && h >= kz_swz_min && w >= 4 && h >= 4) {
			uint32_t *swz = gpu_alloc_mapped_for_gpu(w * h * 4);
			if (!swz)
				return -1;
			kz_swizzle32(swz, d, w, h);
			kz_swz_replace(tex, swz, 1, w, h, 0);
			kz_swz_again++;
			done++;
		}
		kz_ab_n--;
	}
	if (!kz_ab_n)
		kz_swz_paused = 0;
	return kz_ab_n;
}

/* Debug self-test (the loader's kz_swizzle.c, right after vglInit, with
 * selfCheck): for 64x64, 128x64 and 64x128 textures uploaded swizzled, the
 * paths that turn a texture back into rows, each checked against a plain row
 * copy of what the texture must hold: a sub-image update (turned into rows
 * first), the same update written at the swizzled places (what happens when
 * there is no memory for the rows), mipmaps, and vglGetTexDataPointer alone.
 * Returns the number of failures; the counters are reset afterwards. */
int vglKzSwizzleSelfTest(char *buf, int size) {
	static const uint16_t dims[3][2] = { { 64, 64 }, { 128, 64 }, { 64, 128 } };
	static const char *const what[4] = { "sub-image", "sub-image in place", "mipmaps", "rows" };
	int fails = 0, runs = 0, len = 0;
	buf[0] = 0;
	if (!kz_swz_min || kz_swz_min > 64) {
		snprintf(buf, size, "skipped (swizzling off)");
		return 0;
	}
	uint32_t *img = vglMalloc(128 * 64 * 4), *want = vglMalloc(128 * 64 * 4), part[13 * 7];
	if (!img || !want) {
		snprintf(buf, size, "skipped (no memory)");
		vgl_free(img);
		vgl_free(want);
		return 0;
	}
	for (int d = 0; d < 3; d++) {
		for (int path = 0; path < 4; path++) {
			uint32_t w = dims[d][0], h = dims[d][1];
			for (uint32_t i = 0; i < w * h; i++)
				img[i] = i * 2654435761u ^ (w << 20 | h << 8 | path);
			for (int i = 0; i < 13 * 7; i++)
				part[i] = ~((uint32_t)i * 2246822519u + path);
			memcpy(want, img, w * h * 4);
			if (path < 2)
				for (int y = 0; y < 7; y++)
					memcpy(want + (9 + y) * w + 5, part + y * 13, 13 * 4);
			GLuint name = 0;
			glGenTextures(1, &name);
			glBindTexture(GL_TEXTURE_2D, name);
			glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, img);
			texture *tex = &texture_slots[name];
			int ok = kz_swz_ours(tex);
			if (path == 0)
				glTexSubImage2D(GL_TEXTURE_2D, 0, 5, 9, 13, 7, GL_RGBA, GL_UNSIGNED_BYTE, part);
			else if (path == 1)
				ok &= kz_swz_subimage_rect(tex, 0, 5, 9, 13, 7, GL_RGBA, GL_UNSIGNED_BYTE, part) && kz_swz_ours(tex);
			else if (path == 2) {
				glGenerateMipmap(GL_TEXTURE_2D);
				sceGxmTransferFinish(); /* the GPU writes the mip levels; done before the texture is freed */
			}
			const uint32_t *rows = vglGetTexDataPointer(GL_TEXTURE_2D);
			ok &= !kz_swz_ours(tex) && rows && !memcmp(rows, want, w * h * 4);
			glBindTexture(GL_TEXTURE_2D, 0);
			glDeleteTextures(1, &name);
			runs++;
			if (!ok) {
				fails++;
				if (len < size - 40)
					len += snprintf(buf + len, size - len, "%s%ux%u %s", len ? ", " : "failed: ", w, h, what[path]);
			}
		}
	}
	if (!fails)
		snprintf(buf, size, "%d cases, all right", runs);
	vgl_free(img);
	vgl_free(want);
	/* the counters are for the game's textures */
	kz_swz_uploads = kz_swz_kib = kz_swz_us = kz_swz_check_us = kz_swz_full_checks = kz_swz_again = 0;
	memset(kz_swz_back, 0, sizeof(kz_swz_back));
	if (fails) {
		kz_swz_dead = 1; /* no swizzling for the game */
		snprintf(kz_swz_note, sizeof(kz_swz_note), "; the self-test failed, nothing is swizzled");
	}
	return fails;
}

/* ---- residency: drawn pages into video memory ----
 * vitaGL takes all free CDRAM for its video memory pool (96 MiB on a Vita)
 * and puts a texture there when it fits at upload, else in a main memory
 * pool. Katana ZERO's pages need more than the pool, so pages a room draws
 * can end up in main memory while pages no room draws any more stay in
 * video memory; the GPU reads main memory more slowly. Every
 * KZ_RES_EVERY frames: the swizzled page drawn most recently that is outside
 * video memory is copied into it when a block fits; if none fits, a page in
 * video memory not drawn for KZ_RES_COLD frames (nor uploaded in that time)
 * is copied out to the main pool to make room. The GPU's transfer unit
 * copies the bytes (sceGxmTransferCopy, rows to rows: the same bytes, the
 * layout inside does not matter), so the CPU does not wait; the texture
 * takes the new memory once the transfer's notification arrives, and the old
 * memory is freed the way vitaGL frees replaced texture memory. A texture
 * the game replaced or deleted in the meantime keeps what it has. */
#define KZ_RES_EVERY 15
#define KZ_RES_HOT 60
#define KZ_RES_COLD 120
#define KZ_RES_TIMEOUT 600
/* the transfer unit refused a 2048x2048 copy on a Vita (Vita3K takes it):
 * the bytes go as rows of 1024 texels, at most 1024 rows per transfer, each
 * transfer with its own notification word (words 100-107; vitaGL's query
 * fence uses word 0, the loader's GPU timing word 64) */
#define KZ_RES_WORD 100
#define KZ_RES_CHUNKS 8
#define KZ_RES_ROW 4096 /* bytes: 1024 texels of 4 bytes */
static int kz_res_on;
static struct {
	int slot; /* 0: no move under way */
	void *from, *to;
	uint32_t seq, start, chunks;
	int into_vram;
} kz_res;
static uint32_t kz_res_in, kz_res_out, kz_res_in_kib, kz_res_out_kib, kz_res_dropped, kz_res_nofit, kz_res_fail,
	kz_res_timeout, kz_res_seq, kz_res_swaps;
static uint32_t kz_vram_purges, kz_vram_fbo_evicts, kz_vram_fbo_in;
static int kz_res_error; /* the first refused transfer's result */
static uint32_t kz_res_checked, kz_res_bad; /* selfCheck: copies compared with their page, and how many differed */
static int kz_res_cold_seen; /* cold pages in video memory at the last check */

void vglKzSetResidency(int on) {
	kz_res_on = on;
}

static int kz_res_hot(texture *tex) {
	return tex->last_frame != OBJ_NOT_USED && vgl_framecount - tex->last_frame < KZ_RES_HOT;
}

/* frames since the page was drawn, or uploaded if it never was */
static uint32_t kz_res_age(int slot) {
	texture *tex = &texture_slots[slot];
	return vgl_framecount - (tex->last_frame != OBJ_NOT_USED ? tex->last_frame : kz_res_upload[slot]);
}

static int kz_res_start(int slot, int into_vram) {
	texture *tex = &texture_slots[slot];
	uint32_t w, h;
	vglGetTexSizes(&tex->gxm_tex, &w, &h);
	void *to = vgl_memalign(MEM_ALIGNMENT, w * h * 4, into_vram ? VGL_MEM_VRAM : VGL_MEM_RAM);
	/* a page going out may go to vitaGL's other main memory pools when the
	 * main pool has no block that size */
	if (!to && !into_vram)
		to = vgl_memalign(MEM_ALIGNMENT, w * h * 4, VGL_MEM_PHYCONT);
	if (!to && !into_vram)
		to = vgl_memalign(MEM_ALIGNMENT, w * h * 4, VGL_MEM_BUDGET);
	if (!to)
		return 0;
	volatile unsigned int *words = sceGxmGetNotificationRegion();
	uint32_t rows = w * h * 4 / KZ_RES_ROW, chunks = (rows + 1023) / 1024; /* sizes are powers of two >= 64 */
	if (!words || chunks > KZ_RES_CHUNKS) {
		vgl_free(to);
		kz_res_fail++;
		return 0;
	}
	kz_res_seq++;
	for (uint32_t c = 0; c < chunks; c++)
		words[KZ_RES_WORD + c] = 0;
	uint32_t c;
	int r = 0;
	for (c = 0; c < chunks; c++) {
		uint32_t n = rows - c * 1024 < 1024 ? rows - c * 1024 : 1024;
		SceGxmNotification done = { &words[KZ_RES_WORD + c], kz_res_seq };
		r = sceGxmTransferCopy(1024, n, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE, SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR,
			SCE_GXM_TRANSFER_LINEAR, (uint8_t *)tex->data + c * 1024 * KZ_RES_ROW, 0, 0, KZ_RES_ROW,
			SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)to + c * 1024 * KZ_RES_ROW, 0, 0,
			KZ_RES_ROW, NULL, 0, &done);
		if (r < 0)
			break;
	}
	if (r < 0) {
		if (!kz_res_error)
			kz_res_error = r;
		kz_res_fail++;
		if (c == 0) {
			vgl_free(to);
			return 0;
		}
		/* transfers already queued write into "to": it is dropped once they
		 * are done, through the usual finish (its texture check fails) */
		kz_res.slot = slot;
		kz_res.from = NULL;
		kz_res.to = to;
		kz_res.seq = kz_res_seq;
		kz_res.start = vgl_framecount;
		kz_res.chunks = c;
		kz_res.into_vram = into_vram;
		return 1;
	}
	kz_res.slot = slot;
	kz_res.from = tex->data;
	kz_res.to = to;
	kz_res.seq = kz_res_seq;
	kz_res.start = vgl_framecount;
	kz_res.chunks = chunks;
	kz_res.into_vram = into_vram;
	return 1;
}

static void kz_res_finish(void);

/* Called from gpu_free_texture_data before tex->data is freed or queued for GC:
 * if an async residency transfer is currently reading this buffer, wait for the
 * transfer unit to finish and drop the copy so we never free a live DMA source. */
void vgl_kz_on_free_tex_data(void *data) {
	if (!kz_res.slot || !data || kz_res.from != data)
		return;
	sceGxmTransferFinish();
	vgl_free(kz_res.to);
	kz_res_dropped++;
	kz_res.slot = 0;
}

static void kz_res_finish(void) {
	volatile unsigned int *words = sceGxmGetNotificationRegion();
	uint32_t ready = 0;
	for (uint32_t c = 0; c < kz_res.chunks; c++)
		ready += words[KZ_RES_WORD + c] == kz_res.seq;
	if (ready != kz_res.chunks) {
		if (vgl_framecount - kz_res.start > KZ_RES_TIMEOUT) {
			/* no notification (a system that does not do transfers): the new
			 * block is left as it is, nothing else changes */
			kz_res_timeout++;
			kz_res_on = 0;
			kz_res.slot = 0;
		}
		return;
	}
	texture *tex = &texture_slots[kz_res.slot];
	if (kz_swz_ours(tex) && tex->data == kz_res.from) {
		uint32_t w, h;
		vglGetTexSizes(&tex->gxm_tex, &w, &h);
		/* selfCheck: the copy byte for byte against the page (reads both
		 * memories with the CPU, a short stall each time) */
		if (kz_swz_check_all) {
			kz_res_checked++;
			if (memcmp(kz_res.from, kz_res.to, w * h * 4)) {
				kz_res_bad++;
				kz_res_on = 0;
				vgl_free(kz_res.to);
				kz_res.slot = 0;
				return;
			}
		}
		void *to = kz_res.to;
		int into_vram = kz_res.into_vram;
		/* Clear kz_res.slot BEFORE kz_swz_replace calls gpu_free_texture_data(tex),
		 * otherwise vgl_kz_on_free_tex_data sees kz_res.from == tex->data and frees 'to'! */
		kz_res.slot = 0;
		kz_swz_replace(tex, to, 1, w, h, 1);
		if (into_vram) {
			kz_res_in++;
			kz_res_in_kib += w * h / 256;
		} else {
			kz_res_out++;
			kz_res_out_kib += w * h / 256;
		}
	} else {
		void *to = kz_res.to;
		kz_res.slot = 0;
		vgl_free(to);
		kz_res_dropped++;
	}
}

static void kz_gc_wait_idle(void) {
#ifndef HAVE_SINGLE_THREADED_GC
	sceKernelWaitSema(gc_mutex[1], FRAME_PURGE_FREQ, NULL);
	sceKernelSignalSema(gc_mutex[1], FRAME_PURGE_FREQ);
#endif
}

static int kz_purge_has_vram(void) {
	for (int k = 0; k < FRAME_PURGE_FREQ; k++) {
		for (int i = 0; i < FRAME_PURGE_LIST_SIZE && frame_purge_list[k][i]; i++) {
			if (vgl_mem_get_type_by_addr(frame_purge_list[k][i]) == VGL_MEM_VRAM)
				return 1;
		}
	}
	return 0;
}

/* Force-purge queued deletions when a VRAM allocation fails so freshly flushed
 * pages do not push new textures or surfaces into main memory. */
static void *kz_gc_drain_vram(uint32_t size) {
	kz_gc_wait_idle();
	void *p = vgl_memalign(MEM_ALIGNMENT, size, VGL_MEM_VRAM);
	if (p)
		return p;
	if (!kz_res.slot && !kz_purge_has_vram())
		return NULL;
	vgl_kz_finish_gpu();
	if (kz_res.slot)
		kz_res_finish();
	if (!kz_purge_has_vram())
		return vgl_memalign(MEM_ALIGNMENT, size, VGL_MEM_VRAM);
	for (int cyc = 0; cyc < FRAME_PURGE_FREQ; cyc++) {
#ifdef HAVE_SINGLE_THREADED_GC
		garbage_collector(0, NULL);
#else
		sceKernelWaitSema(gc_mutex[1], 1, NULL);
		sceKernelSignalSema(gc_mutex[0], 1);
		kz_gc_wait_idle();
#endif
		kz_vram_purges++;
		p = vgl_memalign(MEM_ALIGNMENT, size, VGL_MEM_VRAM);
		if (p)
			return p;
		if (!kz_purge_has_vram())
			break;
	}
	return NULL;
}

static void *kz_alloc_main_ram(uint32_t size) {
	void *p = vgl_memalign(MEM_ALIGNMENT, size, VGL_MEM_RAM);
	if (!p)
		p = vgl_memalign(MEM_ALIGNMENT, size, VGL_MEM_PHYCONT);
	if (!p)
		p = vgl_memalign(MEM_ALIGNMENT, size, VGL_MEM_BUDGET);
	return p;
}

/* Synchronously evict the oldest swizzled page(s) from VRAM to make room for a
 * full-resolution render target surface (e.g. 1280x720 application_surface). */
static void *kz_evict_swz_for_vram(uint32_t size, texture *skip) {
	void *res = NULL;
	for (int tries = 0; tries < 4 && !res; tries++) {
		int best_fit = -1, best_any = -1;
		uint32_t fit_age = 0, any_age = 0;
		for (int i = 1; i < TEXTURES_NUM; i++) {
			texture *t = &texture_slots[i];
			if (t == skip || !kz_swz_ours(t) || vgl_mem_get_type_by_addr(t->data) != VGL_MEM_VRAM)
				continue;
			uint32_t w = 0, h = 0;
			vglGetTexSizes(&t->gxm_tex, &w, &h);
			uint32_t bytes = w * h * 4;
			if ((bytes % KZ_RES_ROW) != 0)
				continue;
			uint32_t age = kz_res_age(i);
			if (bytes >= size && (best_fit < 0 || age > fit_age)) {
				best_fit = i;
				fit_age = age;
			}
			if (best_any < 0 || age > any_age) {
				best_any = i;
				any_age = age;
			}
		}
		int pick = best_fit >= 0 ? best_fit : best_any;
		if (pick < 0)
			break;
		texture *tex = &texture_slots[pick];
		uint32_t w = 0, h = 0;
		vglGetTexSizes(&tex->gxm_tex, &w, &h);
		void *to = kz_alloc_main_ram(w * h * 4);
		if (!to)
			break;
		vgl_kz_finish_gpu();
		if (kz_res.slot)
			kz_res_finish();
		if (!kz_swz_ours(tex) || vgl_mem_get_type_by_addr(tex->data) != VGL_MEM_VRAM) {
			vgl_free(to);
			break;
		}
		vglGetTexSizes(&tex->gxm_tex, &w, &h);
		uint32_t rows = w * h * 4 / KZ_RES_ROW, chunks = (rows + 1023) / 1024;
		int r = 0;
		for (uint32_t c = 0; c < chunks; c++) {
			uint32_t n = rows - c * 1024 < 1024 ? rows - c * 1024 : 1024;
			r = sceGxmTransferCopy(1024, n, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE, SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR,
				SCE_GXM_TRANSFER_LINEAR, (uint8_t *)tex->data + c * 1024 * KZ_RES_ROW, 0, 0, KZ_RES_ROW,
				SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)to + c * 1024 * KZ_RES_ROW, 0, 0,
				KZ_RES_ROW, NULL, 0, NULL);
			if (r < 0)
				break;
		}
		sceGxmTransferFinish();
		if (r < 0) {
			vgl_free(to);
			kz_res_fail++;
			if (!kz_res_error)
				kz_res_error = r;
			break;
		}
		kz_swz_replace(tex, to, 1, w, h, 1);
		kz_vram_fbo_evicts++;
		kz_res_out++;
		kz_res_out_kib += w * h / 256;
		res = kz_gc_drain_vram(size);
	}
	return res;
}

/* Called by gpu_alloc_texture instead of gpu_alloc_mapped_for_gpu. */
static void *kz_alloc_tex_mem(uint32_t tex_size, int is_surface, texture *skip) {
	if (!kz_res_on || tex_size < 64 * 1024)
		return gpu_alloc_mapped_for_gpu(tex_size);
	void *p = vgl_memalign(MEM_ALIGNMENT, tex_size, VGL_MEM_VRAM);
	if (p)
		return p;
	p = kz_gc_drain_vram(tex_size);
	if (p)
		return p;
	if (is_surface && tex_size >= 512 * 1024) {
		p = kz_evict_swz_for_vram(tex_size, skip);
		if (p)
			return p;
	}
	return gpu_alloc_mapped_for_gpu(tex_size);
}

static uint32_t kz_res_hash(const void *buf, uint32_t bytes, uint32_t *out_xor) {
	const uint32_t *p = (const uint32_t *)buf;
	uint32_t n = bytes >> 2, sum = 0, x = 0;
	for (uint32_t i = 0; i < n; i++) {
		uint32_t v = p[i];
		sum += v;
		x = ((x << 5) | (x >> 27)) ^ v;
	}
	*out_xor = x;
	return sum;
}

/* Chunked in-place VRAM/RAM swap when neither pool holds a contiguous full-page block. */
static int kz_res_swap_inplace(int hot_slot, int cold_slot) {
	texture *hot = &texture_slots[hot_slot], *cold = &texture_slots[cold_slot];
	if (!kz_swz_ours(hot) || !kz_swz_ours(cold))
		return 0;
	if (vgl_mem_get_type_by_addr(hot->data) == VGL_MEM_VRAM || vgl_mem_get_type_by_addr(cold->data) != VGL_MEM_VRAM)
		return 0;
	uint32_t hw = 0, hh = 0, cw = 0, ch = 0;
	vglGetTexSizes(&hot->gxm_tex, &hw, &hh);
	vglGetTexSizes(&cold->gxm_tex, &cw, &ch);
	uint32_t size = hw * hh * 4;
	if (cw * ch * 4 != size || size < 512 * 1024 || (size % KZ_RES_ROW) != 0)
		return 0;
	uint32_t chunk = size < 1024 * 1024 ? size : 1024 * 1024;
	void *tmp = kz_alloc_main_ram(chunk);
	if (!tmp && chunk > 512 * 1024) {
		chunk = 512 * 1024;
		tmp = kz_alloc_main_ram(chunk);
	}
	if (!tmp)
		return 0;
	vgl_kz_finish_gpu();
	uint32_t hs = 0, hx = 0, cs = 0, cx = 0;
	if (kz_swz_check_all) {
		hs = kz_res_hash(hot->data, size, &hx);
		cs = kz_res_hash(cold->data, size, &cx);
	}
	uint32_t batches = 0;
	for (uint32_t off = 0; off < size; ) {
		uint32_t cur = size - off < chunk ? size - off : chunk;
		uint32_t rows = cur / KZ_RES_ROW;
		int r = sceGxmTransferCopy(1024, rows, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
			SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)cold->data + off, 0, 0,
			KZ_RES_ROW, SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, tmp, 0, 0, KZ_RES_ROW, NULL,
			0, NULL);
		if (r < 0) {
			if (off > 0) {
				sceGxmTransferFinish();
				kz_res_on = 0;
			}
			vgl_free(tmp);
			kz_res_fail++;
			if (!kz_res_error)
				kz_res_error = r;
			return 0;
		}
		r = sceGxmTransferCopy(1024, rows, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
			SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)hot->data + off, 0, 0,
			KZ_RES_ROW, SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)cold->data + off,
			0, 0, KZ_RES_ROW, NULL, 0, NULL);
		if (r < 0) {
			sceGxmTransferFinish();
			vgl_free(tmp);
			kz_res_fail++;
			if (!kz_res_error)
				kz_res_error = r;
			kz_res_on = 0;
			return 0;
		}
		r = sceGxmTransferCopy(1024, rows, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
			SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, tmp, 0, 0, KZ_RES_ROW,
			SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)hot->data + off, 0, 0,
			KZ_RES_ROW, NULL, 0, NULL);
		if (r < 0) {
			sceGxmTransferFinish();
			vgl_free(tmp);
			kz_res_fail++;
			if (!kz_res_error)
				kz_res_error = r;
			kz_res_on = 0;
			return 0;
		}
		off += cur;
		batches++;
		if ((batches & 3) == 0 || off >= size)
			sceGxmTransferFinish();
	}
	if (kz_swz_check_all) {
		uint32_t hx2 = 0, cx2 = 0;
		uint32_t hs2 = kz_res_hash(cold->data, size, &hx2);
		uint32_t cs2 = kz_res_hash(hot->data, size, &cx2);
		kz_res_checked += 2;
		if (hs2 != hs || hx2 != hx || cs2 != cs || cx2 != cx) {
			kz_res_bad++;
			kz_res_on = 0;
		}
	}
	void *vp = cold->data, *rp = hot->data;
	kz_swz_set_data(hot, vp, hw, hh);
	kz_swz_set_data(cold, rp, cw, ch);
	vgl_free(tmp);
	kz_res_in++;
	kz_res_in_kib += size / 1024;
	kz_res_out++;
	kz_res_out_kib += size / 1024;
	kz_res_swaps++;
	return 1;
}

/* the loader's kz_swizzle.c, each frame on the GL thread */
void vglKzResidency(void) {
	if (!kz_res_on || kz_swz_paused || kz_swz_dead)
		return;
	if (kz_res.slot) {
		kz_res_finish();
		return;
	}
	if (vgl_framecount % KZ_RES_EVERY)
		return;
	/* Safety net: if a large linear surface or texture ever ended up outside VRAM,
	 * move it back to VRAM synchronously at the frame boundary. */
	for (int i = 1; i < TEXTURES_NUM; i++) {
		texture *tex = &texture_slots[i];
		if (tex->status != TEX_VALID || !tex->data || kz_swz_ours(tex) || tex->mip_count != 1 ||
			vglGetTexFormat(&tex->gxm_tex) != SCE_GXM_TEXTURE_FORMAT_U8U8U8U8_ABGR ||
			vglGetTexData(&tex->gxm_tex) != tex->data ||
			vgl_mem_get_type_by_addr(tex->data) == VGL_MEM_VRAM)
			continue;
		if (!tex->ref_counter && !kz_res_hot(tex))
			continue;
		uint32_t w = 0, h = 0;
		vglGetTexSizes(&tex->gxm_tex, &w, &h);
		uint32_t aligned_w = VGL_ALIGN(w, 8);
		uint32_t sz = aligned_w * h * 4;
		if (sz < 512 * 1024)
			continue;
		void *to = vgl_memalign(MEM_ALIGNMENT, sz, VGL_MEM_VRAM);
		if (!to)
			to = kz_gc_drain_vram(sz);
		if (!to)
			to = kz_evict_swz_for_vram(sz, tex);
		if (!to)
			break;
		vgl_kz_finish_gpu();
		int r = 0;
		for (uint32_t y0 = 0; y0 < h && r >= 0; y0 += 1024) {
			uint32_t th = h - y0 < 1024 ? h - y0 : 1024;
			for (uint32_t x0 = 0; x0 < aligned_w && r >= 0; x0 += 1024) {
				uint32_t tw = aligned_w - x0 < 1024 ? aligned_w - x0 : 1024;
				uint32_t off = (y0 * aligned_w + x0) * 4;
				r = sceGxmTransferCopy(tw, th, 0, 0, SCE_GXM_TRANSFER_COLORKEY_NONE,
					SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)tex->data + off, 0, 0,
					aligned_w * 4, SCE_GXM_TRANSFER_FORMAT_U8U8U8U8_ABGR, SCE_GXM_TRANSFER_LINEAR, (uint8_t *)to + off,
					0, 0, aligned_w * 4, NULL, 0, NULL);
			}
		}
		sceGxmTransferFinish();
		if (r < 0) {
			vgl_free(to);
			break;
		}
		kz_swz_replace(tex, to, 0, w, h, 1);
		if (tex->ref_counter)
			vgl_kz_rebind_fbo_tex(tex, to);
		kz_vram_fbo_in++;
		return;
	}
	int hot = 0, ncold = 0;
	static uint16_t cold[64]; /* video memory pages not drawn for KZ_RES_COLD frames, coldest first */
	for (int i = 1; i < TEXTURES_NUM; i++) {
		texture *tex = &texture_slots[i];
		if (!kz_swz_ours(tex))
			continue;
		int in_vram = vgl_mem_get_type_by_addr(tex->data) == VGL_MEM_VRAM;
		if (!in_vram && kz_res_hot(tex)) {
			if (!hot || tex->last_frame > texture_slots[hot].last_frame)
				hot = i;
		} else if (in_vram && kz_res_age(i) >= KZ_RES_COLD && ncold < 64) {
			int j = ncold++;
			while (j > 0 && kz_res_age(cold[j - 1]) < kz_res_age(i)) {
				cold[j] = cold[j - 1];
				j--;
			}
			cold[j] = i;
		}
	}
	kz_res_cold_seen = ncold;
	if (!hot)
		return;
	if (kz_res_start(hot, 1))
		return;
	/* no block fits: a cold page goes out (the coldest one there is room
	 * for in main memory); the next check tries the drawn page again */
	for (int c = 0; c < ncold; c++)
		if (kz_res_start(cold[c], 0))
			return;
	for (int c = 0; c < ncold; c++)
		if (kz_res_swap_inplace(hot, cold[c]))
			return;
	kz_res_nofit++;
}

/* one line for the loader's log: the counts above, and where the textures
 * are (video memory or one of vitaGL's main memory pools), apart for those
 * drawn in the last 60 frames */
void vglKzSwizzleReport(char *buf, int size) {
	uint32_t live = 0, kib = 0, n[2][3] = { { 0 } }, sz[2][3] = { { 0 } };
	for (int i = 1; i < TEXTURES_NUM; i++) {
		texture *tex = &texture_slots[i];
		if (tex->status != TEX_VALID || !tex->data)
			continue;
		uint32_t w, h;
		vglGetTexSizes(&tex->gxm_tex, &w, &h);
		uint32_t bytes = w * h * tex_format_to_bytespp(vglGetTexFormat(&tex->gxm_tex));
		if (kz_swz_ours(tex)) {
			live++;
			kib += bytes / 1024;
		}
		int hot = tex->last_frame != OBJ_NOT_USED && vgl_framecount - tex->last_frame < 60;
		vglMemType type = vgl_mem_get_type_by_addr(tex->data);
		int pool = type == VGL_MEM_VRAM ? 0 : type == VGL_MEM_RAM ? 1 : 2;
		n[hot][pool]++;
		sz[hot][pool] += bytes;
	}
	snprintf(buf, size,
		"%u textures swizzled now (%u MiB); %u uploads swizzled (%u MiB in %u ms, checks %u ms, %u of them texel by texel), %u failed a check; turned back to linear: %u by the A/B test, %u for sub-image updates, %u for mipmaps, %u for framebuffers, %u for data pointers; no memory for rows %u times (sub-image updates %u written swizzled, %u dropped; refused: %u mipmaps, %u framebuffers, %u data pointers, %u A/B); %u swizzled again; drawn in the last 60 frames: %u in video memory (%.1f MiB), %u in the main memory pool (%.1f MiB), %u elsewhere (%.1f MiB); others: %u (%.1f MiB), %u (%.1f MiB), %u (%.1f MiB)%s%s",
		live, kib / 1024, kz_swz_uploads, kz_swz_kib / 1024, kz_swz_us / 1000, kz_swz_check_us / 1000, kz_swz_full_checks,
		kz_swz_check_fail, kz_swz_back[0], kz_swz_back[1], kz_swz_back[2], kz_swz_back[3], kz_swz_back[4],
		kz_swz_back_fail, kz_swz_sub_swizzled, kz_swz_sub_lost, kz_swz_refused[2], kz_swz_refused[3], kz_swz_refused[4],
		kz_swz_refused[0], kz_swz_again, n[1][0], sz[1][0] / 1048576.0, n[1][1], sz[1][1] / 1048576.0, n[1][2],
		sz[1][2] / 1048576.0, n[0][0], sz[0][0] / 1048576.0, n[0][1], sz[0][1] / 1048576.0, n[0][2],
		sz[0][2] / 1048576.0, kz_swz_paused ? "; paused (A/B test)" : "", kz_swz_note);
	kz_swz_note[0] = 0;
	if (kz_res_on || kz_res_timeout) {
		int len = strlen(buf);
		snprintf(buf + len, size - len,
			"; residency: %u pages into video memory (%u MiB), %u out (%u MiB), %u dropped (replaced while copied), %u times nothing fitted (cold pages in video memory at the last check: %d), %u transfers refused (first %08x), %u timed out, copies checked byte by byte %u (%u differ); vram purge: purged %u GC cycles, %u pages evicted for surfaces, %u surfaces moved into video memory, %u in-place swaps%s",
			kz_res_in, kz_res_in_kib / 1024, kz_res_out, kz_res_out_kib / 1024, kz_res_dropped, kz_res_nofit,
			kz_res_cold_seen, kz_res_fail, kz_res_error, kz_res_timeout, kz_res_checked, kz_res_bad,
			kz_vram_purges, kz_vram_fbo_evicts, kz_vram_fbo_in, kz_res_swaps,
			kz_res.slot ? ", a copy under way" : "");
	}
}
