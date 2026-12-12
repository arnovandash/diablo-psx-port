/* PsyCross smoke test: 320x240 draw env, 4-bit CLUT texture upload, POLY_FT4 (one semi-transparent),
 * POLY_G4, DrawOTag, VSync, keyboard pad. Prints size checks to the console (stdout). */
#include <stdio.h>
#include <string.h>
#include <libetc.h>
#include <libgte.h>
#include <libgpu.h>
#include <libpad.h>
#include <PsyX/PsyX_public.h>

#define OT_LEN 8

static DISPENV disp;
static DRAWENV draw;
static u_long ot[OT_LEN];
static POLY_FT4 ft4[2];
static POLY_G4 g4;
static unsigned char padbuf[2][34]; /* raw PADRAW buffers filled by PsyCross (libetc PadRead is a stub) */

int main(int argc, char **argv)
{
	RECT16 r;
	u_short clut[16];
	u_short tex[16 * 4]; /* 16x16 pixels, 4 bpp = 4 halfwords per row */
	int i, x, y, frame = 0, px = 160, py = 120;

	printf("sizeof(OT_TAG)=%d P_TAG=%d POLY_FT4=%d POLY_G4=%d u_long=%d void*=%d\n",
	       (int)sizeof(OT_TAG), (int)sizeof(P_TAG), (int)sizeof(POLY_FT4), (int)sizeof(POLY_G4),
	       (int)sizeof(u_long), (int)sizeof(void *));
#if !USE_EXTENDED_PRIM_POINTERS
	if (sizeof(POLY_FT4) != 40 || sizeof(OT_TAG) != 4 || sizeof(P_TAG) != 8 || sizeof(u_long) != 4)
		printf("SMOKE FAIL: primitive layout differs from PSX\n");
#endif

	PsyX_Initialise("diablo-psx-port smoke", 640, 480, 0);
	ResetGraph(0);
	InitGeom();
	SetVideoMode(MODE_NTSC); /* on Emscripten this is what starts the vblank timer loop */
	PadInitDirect(padbuf[0], padbuf[1]);
	PadStartCom();

	SetDefDispEnv(&disp, 0, 0, 320, 240);
	SetDefDrawEnv(&draw, 0, 0, 320, 240);
	draw.isbg = 1;
	setRGB0(&draw, 20, 20, 60);
	PutDispEnv(&disp);
	PutDrawEnv(&draw);
	SetDispMask(1);

	/* CLUT: 0 transparent, 1..15 ramp of colours (15-bit, STP bit set on nonzero) */
	clut[0] = 0;
	for (i = 1; i < 16; i++) {
		int rr = i * 2, gg = 31 - i * 2 > 0 ? 31 - i * 2 : 0, bb = (i & 1) ? 31 : 8;
		clut[i] = (u_short)(rr | (gg << 5) | (bb << 10) | 0x8000);
	}
	setRECT(&r, 0, 480, 16, 1);
	LoadImage(&r, (u_long *)clut);

	/* 16x16 checker + gradient in 4 bpp */
	memset(tex, 0, sizeof tex);
	for (y = 0; y < 16; y++)
		for (x = 0; x < 16; x++) {
			int c = ((x / 4 + y / 4) & 1) ? 1 + (x + y) / 3 % 15 : 0;
			tex[y * 4 + x / 4] |= (u_short)(c << ((x & 3) * 4));
		}
	setRECT(&r, 512, 0, 4, 16);
	LoadImage(&r, (u_long *)tex);
	DrawSync(0);

	for (;;) {
		/* PADRAW.buttons[0] is active-low: bit4 up, 5 right, 6 down, 7 left (default keys: arrows/WASD) */
		unsigned char b = padbuf[0][2];
		if (!(b & 0x80)) px -= 2;
		if (!(b & 0x20)) px += 2;
		if (!(b & 0x10)) py -= 2;
		if (!(b & 0x40)) py += 2;

		ClearOTagR(ot, OT_LEN);

		/* opaque textured quad (draggable with the d-pad) */
		SetPolyFT4(&ft4[0]);
		setXY4(&ft4[0], px - 32, py - 32, px + 32, py - 32, px - 32, py + 32, px + 32, py + 32);
		setUV4(&ft4[0], 0, 0, 15, 0, 0, 15, 15, 15);
		setRGB0(&ft4[0], 128, 128, 128);
		ft4[0].tpage = getTPage(0, 0, 512, 0);
		ft4[0].clut = getClut(0, 480);
		addPrim(&ot[2], &ft4[0]);

		/* semi-transparent textured quad overlapping it, additive (abr 1) */
		SetPolyFT4(&ft4[1]);
		setSemiTrans(&ft4[1], 1);
		setXY4(&ft4[1], px, py, px + 64, py, px, py + 64, px + 64, py + 64);
		setUV4(&ft4[1], 0, 0, 15, 0, 0, 15, 15, 15);
		setRGB0(&ft4[1], 128, 128, 128);
		ft4[1].tpage = getTPage(0, 1, 512, 0);
		ft4[1].clut = getClut(0, 480);
		addPrim(&ot[1], &ft4[1]);

		/* gouraud quad */
		SetPolyG4(&g4);
		setXY4(&g4, 20, 20, 120, 20, 20, 90, 120, 90);
		setRGB0(&g4, 255, 0, 0);
		setRGB1(&g4, 0, 255, 0);
		setRGB2(&g4, 0, 0, 255);
		setRGB3(&g4, 255, 255, 0);
		addPrim(&ot[3], &g4);

		DrawSync(0);
		VSync(0);
		PutDispEnv(&disp);
		PutDrawEnv(&draw);
		DrawOTag(&ot[OT_LEN - 1]);
		frame++;
		if (frame == 1) printf("smoke: first frame submitted\n");
	}
	return 0;
}
