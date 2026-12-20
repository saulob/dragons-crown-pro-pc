/* The render resolutions the launcher offers and the game code that selects them. */
#ifndef DCP_RESOLUTION_H
#define DCP_RESOLUTION_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *key;  /* render_resolution in dcp.ini */
    const char *name; /* launcher label */
    int width, height;
    int pro_memory;   /* the game's PS4 Pro path: its larger graphics memory, sized for 3840 x 2160 */
} DcpResolution;

#define DCP_RESOLUTION_COUNT 6
extern const DcpResolution dcp_resolutions[DCP_RESOLUTION_COUNT];

/* Index of the key, 0 (native) when it is not listed. */
int dcp_resolution_index(const char *key);

typedef struct {
    const char *key;
    const char *name;
    int width, height;
} DcpAspectRatio;

#define DCP_ASPECT_COUNT 6
extern const DcpAspectRatio dcp_aspect_ratios[DCP_ASPECT_COUNT];

/* Index of the key, 0 (16:9 Original) when it is not listed. */
int dcp_aspect_index(const char *key);

/* The width is aligned to the 8-pixel tile; a target above the 4K pixel count keeps its ratio and loses height. */
DcpResolution dcp_render_target(const DcpResolution *resolution, const DcpAspectRatio *aspect);

/* One `mov reg, imm32` in the game that holds a render width or height. */
typedef struct {
    uint32_t offset; /* image offset of the opcode */
    uint8_t opcode_length;
    uint8_t opcode[2];
    uint32_t value;  /* the original immediate */
    int height;
} DcpResolutionSite;

/* Writes the resolution's width and height into every site after checking each one still holds the original
 * instruction. Returns 0 and a message in `error` when the image does not match; nothing is written then. */
int dcp_apply_resolution(unsigned char *image, uint64_t image_size, const DcpResolutionSite *sites, size_t count,
                         const DcpResolution *resolution, char *error, size_t error_size);

/* 1 for the shapes True Ultrawide applies to: wider than 16:9. */
int dcp_true_ultrawide_applies(const DcpAspectRatio *aspect);

/* The factor True Ultrawide widens the scene's horizontal extent by: the render target's width per height over 16:9's,
 * or 1 when it does not apply to the aspect ratio. The vertical extent is never changed. */
double dcp_true_ultrawide_scale(const DcpAspectRatio *aspect, const DcpResolution *target);

/* 1 for the shapes True Aspect Ratio applies to: narrower than 16:9. */
int dcp_true_aspect_applies(const DcpAspectRatio *aspect);

/* The factor True Aspect Ratio adds to the view's height: the render target's height per width over 16:9's, or 1 when it
 * does not apply to the aspect ratio. */
double dcp_true_aspect_growth(const DcpAspectRatio *aspect, const DcpResolution *target);

/* Index of the listed shape closest to a screen of that size, 0 (16:9) when the size is not positive. */
int dcp_aspect_closest(int width, int height);

/* The aspect_ratio value that follows the display instead of naming a shape; it has no index in dcp_aspect_ratios. */
#define DCP_ASPECT_AUTO_KEY "auto"

/* 1 for DCP_ASPECT_AUTO_KEY. */
int dcp_aspect_is_auto(const char *key);

/* Index into dcp_aspect_ratios of the shape the saved aspect_ratio `key` selects on a display of that size, taken in
 * landscape. Automatic is the closest listed shape, 16:9 without a positive size; any other key is dcp_aspect_index. */
int dcp_aspect_resolve(const char *key, int display_width, int display_height);

/* A `vmovss xmm0, [rip+disp32]` in the scene pass setup that loads one horizontal extent of a fixed 16:9 orthographic
 * canvas (1280 x 720 or 812 x 456). */
typedef struct {
    uint32_t offset; /* image offset of the instruction */
    float value;     /* the constant it loads */
} DcpOrthoSite;

#define DCP_PASS_ORTHO_SITE_COUNT 6
/* The same six loads at the same offsets in every build that sets GameBuild::true_ultrawide. */
extern const DcpOrthoSite dcp_pass_ortho_sites[DCP_PASS_ORTHO_SITE_COUNT];

/* Points site i at float i of the block at `slot_offset` and writes there the site's value times `scale`. The block is
 * caller memory past the image (`slot_offset >= image_size`) within a 32-bit displacement of every site. Every site is
 * checked first: its opcode, and a constant inside the image that holds its value. Returns 0 and a message in `error`
 * when one does not match; nothing is written then. */
int dcp_apply_true_ultrawide(unsigned char *image, uint64_t image_size, uint64_t slot_offset, const DcpOrthoSite *sites,
                             size_t count, double scale, char *error, size_t error_size);

#define DCP_SIGNATURE_MAX 64

/* A render size site found by its instruction context: `pattern` is the window of `length` bytes that holds the site at
 * `lead`; a byte with compare 0 is a relocated displacement and is not compared. */
typedef struct {
    uint8_t length;
    uint8_t lead;
    uint8_t opcode_length;
    uint8_t opcode[2];
    uint32_t value;
    int height;
    uint8_t pattern[DCP_SIGNATURE_MAX];
    uint8_t compare[DCP_SIGNATURE_MAX];
} DcpResolutionSignature;

typedef struct {
    int matches;  /* 2 means two or more */
    uint32_t offset;
    int valid;    /* one match, and the site's bytes hold */
} DcpResolutionSignatureResult;

#define DCP_RENDER_SIZE_SIGNATURE_COUNT 23
/* The 23 render size sites of every build with a table, for the builds that set GameBuild::resolution_by_signature. */
extern const DcpResolutionSignature dcp_render_size_signatures[DCP_RENDER_SIZE_SIGNATURE_COUNT];

/* Finds every signature's site and checks its bytes. Returns 1 and fills `sites` only when all of them are found once,
 * valid and not overlapping; otherwise 0 and `sites` is left alone. Reads the image only. */
int dcp_find_resolution_sites(const unsigned char *image, uint64_t image_size, const DcpResolutionSignature *signatures,
                              size_t count, DcpResolutionSite *sites, DcpResolutionSignatureResult *results);

#ifdef __cplusplus
}
#endif

#endif
