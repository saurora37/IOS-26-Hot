/*
 * heic_probe: check that ImageIO can actually decode HEIC on this system.
 * The stock iOS wallpaper layers and Camera.app HEIF photos are HEVC-in-HEIF;
 * without a working mediaserverd / VideoToolbox decode path ImageIO has no
 * HEIC decoder.  A 64x64 HEIC sample is embedded below; optional file paths
 * are decoded too.
 */
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>
#import <CoreGraphics/CoreGraphics.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char kHeicHex[] =
    "0000001c6674797068656963000000006d696631686569636d6961660000013f6d657461000000000000002168646c720000"
    "00000000000070696374000000000000000000000000000000000e7069746d00000000000100000022696c6f630000000044"
    "40000100010000000001630001000000000000003e0000002369696e6600000000000100000015696e666502000000000100"
    "006876633100000000bf69707270000000a16970636f00000075687663430103700000000000000000001ef000fcfdf8f800"
    "000f03200001001840010c01ffff03700000030090000003000003001eba0240210001002842010103700000030090000003"
    "000003001ea020810596ea4929ae6c08000003000800000300084022000100074401c172b022400000001469737065000000"
    "000000004000000040000000107069786900000000030808080000001669706d610000000000000001000103810283000000"
    "466d6461740000003a2801af1380ab0bc8afd78f7d4f59e7ffbbc4bea5665bdfd04cd4ce6d3a37041c7ed562d0c1f9a8fa74"
    "c53d971fa61922c3b7ae54f34f96742fe0";

static int hexval(int c)
{
	if (c >= '0' && c <= '9') return c - '0';
	if (c >= 'a' && c <= 'f') return c - 'a' + 10;
	if (c >= 'A' && c <= 'F') return c - 'A' + 10;
	return -1;
}

static unsigned char *decode_hex(size_t *out_len)
{
	size_t n = strlen(kHeicHex) / 2;
	unsigned char *p = malloc(n);
	for (size_t i = 0; i < n; i++)
		p[i] = (unsigned char)((hexval(kHeicHex[i * 2]) << 4) | hexval(kHeicHex[i * 2 + 1]));
	*out_len = n;
	return p;
}

static int has_type(CFArrayRef types, CFStringRef want)
{
	return CFArrayContainsValue(types, CFRangeMake(0, CFArrayGetCount(types)), want) ? 1 : 0;
}

/* Draw the image into a small RGBA buffer to force actual pixel decode. */
static int draw_probe(CGImageRef img, const char *tag)
{
	size_t w = 64, h = 64;
	uint8_t *buf = calloc(w * h, 4);
	if (!buf) return 0;
	CGColorSpaceRef cs = CGColorSpaceCreateDeviceRGB();
	CGContextRef ctx = CGBitmapContextCreate(buf, w, h, 8, w * 4, cs, kCGImageAlphaPremultipliedLast);
	int ok = 0;
	unsigned long long sum = 0;
	int nonzero = 0;
	if (ctx) {
		CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), img);
		for (size_t i = 0; i < w * h * 4; i++) {
			sum += buf[i];
			nonzero += buf[i] != 0;
		}
		ok = nonzero > 0;
		CGContextRelease(ctx);
	}
	printf("heic_probe: %s draw %s checksum=%llu nonzero=%d\n", tag, ok ? "ok" : "FAIL", sum, nonzero);
	if (ctx) CFRelease(cs);
	free(buf);
	return ok;
}

static void probe_image(CGImageSourceRef src, const char *tag)
{
	if (!src) {
		printf("heic_probe: %s no image source\n", tag);
		return;
	}
	size_t count = CGImageSourceGetCount(src);
	CGImageSourceStatus st0 = CGImageSourceGetStatusAtIndex(src, 0);
	CFStringRef uti = CGImageSourceGetType(src);
	char utibuf[128] = "?";
	if (uti) CFStringGetCString(uti, utibuf, sizeof(utibuf), kCFStringEncodingUTF8);
	printf("heic_probe: %s source count=%zu type=%s status0=%d\n", tag, count, utibuf, (int)st0);
	CGImageRef img = count ? CGImageSourceCreateImageAtIndex(src, 0, NULL) : NULL;
	if (!img) {
		printf("heic_probe: %s image create FAILED\n", tag);
		return;
	}
	printf("heic_probe: %s image %zux%zu bpc=%zu bpp=%zu\n", tag,
	    CGImageGetWidth(img), CGImageGetHeight(img), CGImageGetBitsPerComponent(img), CGImageGetBitsPerPixel(img));
	draw_probe(img, tag);
	CGImageRelease(img);
}

int main(int argc, char **argv)
{
	@autoreleasepool {
		setvbuf(stdout, NULL, _IOLBF, 0);
		printf("heic_probe: start pid=%d\n", (int)getpid());
		CFArrayRef types = CGImageSourceCopyTypeIdentifiers();
		if (types) {
			printf("heic_probe: ImageIO has public.heic=%d public.heif=%d\n",
			    has_type(types, CFSTR("public.heic")), has_type(types, CFSTR("public.heif")));
			CFRelease(types);
		} else {
			printf("heic_probe: no ImageIO type list\n");
		}
		size_t n = 0;
		unsigned char *heic = decode_hex(&n);
		CFDataRef data = CFDataCreate(NULL, heic, (CFIndex)n);
		CGImageSourceRef src = data ? CGImageSourceCreateWithData(data, NULL) : NULL;
		probe_image(src, "embedded");
		if (src) CFRelease(src);
		if (data) CFRelease(data);
		free(heic);
		for (int i = 1; i < argc; i++) {
			CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)argv[i], strlen(argv[i]), false);
			CGImageSourceRef fs = url ? CGImageSourceCreateWithURL(url, NULL) : NULL;
			printf("heic_probe: file %s\n", argv[i]);
			probe_image(fs, "file");
			if (fs) CFRelease(fs);
			if (url) CFRelease(url);
		}
		printf("heic_probe: done\n");
	}
	return 0;
}
