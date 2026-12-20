/*
 * test_window.c - host test: draw a macOS-style window through the software
 * Metal fallback.  No VM, no XNU, no WindowServer, no Mach IPC.
 *
 * This is the first visual step towards the WindowServer harness: it exercises
 * the same path an application uses (device -> queue -> command buffer ->
 * render encoder -> textured quad -> present), with a generated window texture.
 *
 * Build/run: ./Frameworks/Metal/tests/host_window.sh
 */

#include <Metal/MTLSoftware.h>

#ifdef USE_SDL2
#define SDL_MAIN_HANDLED
#include <SDL.h>
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FRAME_WIDTH  1280
#define FRAME_HEIGHT 800
#define TEX_WIDTH    640
#define TEX_HEIGHT   400

/* ------------------------------------------------------------------------- */
/* shaders                                                                   */
/* ------------------------------------------------------------------------- */

static void
vs_colored(const mtl_vertex_in *in, mtl_vertex_out *out)
{
	const float *position = (const float *)mtl_vertex_pointer(in, 0, 16);
	const float *color = (const float *)mtl_vertex_pointer(in, 1, 16);

	out->position = mtl_make_float4(position[0], position[1], position[2],
	    position[3]);
	out->varying[0] = mtl_make_float4(color[0], color[1], color[2], color[3]);
}

static void
vs_textured(const mtl_vertex_in *in, mtl_vertex_out *out)
{
	const float *position = (const float *)mtl_vertex_pointer(in, 0, 16);
	const float *uv = (const float *)mtl_vertex_pointer(in, 1, 8);

	out->position = mtl_make_float4(position[0], position[1], position[2],
	    position[3]);
	out->varying[0] = mtl_make_float4(uv[0], uv[1], 0.0f, 0.0f);
}

static void
fs_varying(const mtl_fragment_in *in, mtl_fragment_out *out)
{
	out->color = in->varying[0];
}

static void
fs_textured(const mtl_fragment_in *in, mtl_fragment_out *out)
{
	const mtl_float4 *tint = (const mtl_float4 *)in->slots[0];
	mtl_float4 texel = mtl_sample_texture(in, 0,
	    mtl_make_float2(in->varying[0].x, in->varying[0].y));

	out->color = mtl_f4_mul(texel, *tint);
}

/* ------------------------------------------------------------------------- */
/* tiny 2D drawing helpers for the window texture                            */
/* ------------------------------------------------------------------------- */

typedef struct {
	float r, g, b, a;
} rgba;

static float
clampf(float value, float low, float high)
{
	if (value < low) {
		return low;
	}
	if (value > high) {
		return high;
	}
	return value;
}

static rgba
mix_rgba(rgba a, rgba b, float t)
{
	t = clampf(t, 0.0f, 1.0f);
	return (rgba) {
		a.r + (b.r - a.r) * t,
		a.g + (b.g - a.g) * t,
		a.b + (b.b - a.b) * t,
		a.a + (b.a - a.a) * t,
	};
}

/* signed distance to a rounded rectangle; negative inside */
static float
rounded_rect_sdf(float px, float py, float x0, float y0, float x1, float y1,
    float radius)
{
	float cx = (x0 + x1) * 0.5f;
	float cy = (y0 + y1) * 0.5f;
	float hx = (x1 - x0) * 0.5f - radius;
	float hy = (y1 - y0) * 0.5f - radius;
	float qx = fabsf(px - cx) - hx;
	float qy = fabsf(py - cy) - hy;
	float ax = fmaxf(qx, 0.0f);
	float ay = fmaxf(qy, 0.0f);

	return sqrtf(ax * ax + ay * ay) + fminf(fmaxf(qx, qy), 0.0f) - radius;
}

static float
rounded_rect_coverage(float px, float py, float x0, float y0, float x1,
    float y1, float radius)
{
	return clampf(0.5f - rounded_rect_sdf(px, py, x0, y0, x1, y1, radius),
	    0.0f, 1.0f);
}

static float
circle_coverage(float px, float py, float cx, float cy, float radius)
{
	float dx = px - cx;
	float dy = py - cy;

	return clampf(0.5f - (sqrtf(dx * dx + dy * dy) - radius), 0.0f, 1.0f);
}

/* source-over compositing, straight alpha */
static void
composite(rgba *dst, rgba src)
{
	float out_alpha = src.a + dst->a * (1.0f - src.a);

	if (out_alpha <= 0.0001f) {
		*dst = (rgba) { 0.0f, 0.0f, 0.0f, 0.0f };
		return;
	}
	dst->r = (src.r * src.a + dst->r * dst->a * (1.0f - src.a)) / out_alpha;
	dst->g = (src.g * src.a + dst->g * dst->a * (1.0f - src.a)) / out_alpha;
	dst->b = (src.b * src.a + dst->b * dst->a * (1.0f - src.a)) / out_alpha;
	dst->a = out_alpha;
}

static void
make_window_texture(unsigned char *pixels)
{
	const rgba titlebar = { 0.905f, 0.905f, 0.925f, 1.0f };
	const rgba sidebar = { 0.945f, 0.945f, 0.955f, 1.0f };
	const rgba content = { 0.975f, 0.975f, 0.982f, 1.0f };
	const rgba border = { 0.700f, 0.700f, 0.735f, 1.0f };
	const rgba separator = { 0.800f, 0.800f, 0.820f, 1.0f };
	const rgba text = { 0.540f, 0.540f, 0.580f, 1.0f };
	const rgba line = { 0.800f, 0.800f, 0.840f, 1.0f };
	const rgba accent = { 0.000f, 0.478f, 1.000f, 1.0f };
	const rgba red = { 1.000f, 0.372f, 0.340f, 1.0f };
	const rgba yellow = { 1.000f, 0.741f, 0.180f, 1.0f };
	const rgba green = { 0.150f, 0.790f, 0.250f, 1.0f };
	int x, y;

	for (y = 0; y < TEX_HEIGHT; y++) {
		for (x = 0; x < TEX_WIDTH; x++) {
			float px = (float)x + 0.5f;
			float py = (float)y + 0.5f;
			rgba out = { 0.0f, 0.0f, 0.0f, 0.0f };
			float shadow_sdf = rounded_rect_sdf(px, py, 22.0f, 12.0f,
			    618.0f, 388.0f, 40.0f);
			float body_sdf = rounded_rect_sdf(px, py, 40.0f, 30.0f,
			    600.0f, 370.0f, 28.0f);
			float body_coverage = clampf(0.5f - body_sdf, 0.0f, 1.0f);

			/* soft drop shadow, visible outside the window body */
			if (shadow_sdf < 30.0f) {
				float alpha = 0.38f *
				    expf(-fmaxf(shadow_sdf, 0.0f) / 18.0f);

				composite(&out, (rgba) { 0.0f, 0.0f, 0.0f,
				    alpha });
			}

			if (body_coverage > 0.0f) {
				rgba body = content;
				float cover;

				if (py < 82.0f) {
					body = titlebar;
				} else if (px < 190.0f) {
					body = sidebar;
				}

				if (py >= 80.0f && py < 83.0f) {
					body = separator;
				}
				if (px >= 188.0f && px < 191.0f && py >= 83.0f) {
					body = separator;
				}
				if (body_sdf > -1.2f) {
					body = border;
				}

				/* window title placeholder */
				cover = rounded_rect_coverage(px, py, 250.0f,
				    46.0f, 390.0f, 62.0f, 8.0f);
				body = mix_rgba(body, text, cover);

				/* sidebar rows */
				cover = rounded_rect_coverage(px, py, 62.0f,
				    110.0f, 168.0f, 124.0f, 6.0f);
				body = mix_rgba(body, line, cover);
				cover = rounded_rect_coverage(px, py, 62.0f,
				    140.0f, 150.0f, 154.0f, 6.0f);
				body = mix_rgba(body, line, cover);
				cover = rounded_rect_coverage(px, py, 62.0f,
				    170.0f, 160.0f, 184.0f, 6.0f);
				body = mix_rgba(body, line, cover);

				/* content lines */
				cover = rounded_rect_coverage(px, py, 220.0f,
				    120.0f, 560.0f, 134.0f, 7.0f);
				body = mix_rgba(body, line, cover);
				cover = rounded_rect_coverage(px, py, 220.0f,
				    150.0f, 520.0f, 164.0f, 7.0f);
				body = mix_rgba(body, line, cover);
				cover = rounded_rect_coverage(px, py, 220.0f,
				    180.0f, 545.0f, 194.0f, 7.0f);
				body = mix_rgba(body, line, cover);
				cover = rounded_rect_coverage(px, py, 220.0f,
				    210.0f, 470.0f, 224.0f, 7.0f);
				body = mix_rgba(body, line, cover);

				/* accent button */
				cover = rounded_rect_coverage(px, py, 220.0f,
				    300.0f, 330.0f, 332.0f, 8.0f);
				body = mix_rgba(body, accent, cover);
				cover = rounded_rect_coverage(px, py, 245.0f,
				    312.0f, 305.0f, 320.0f, 4.0f);
				body = mix_rgba(body, (rgba) { 1.0f, 1.0f, 1.0f,
				    1.0f }, cover);

				/* traffic lights */
				cover = circle_coverage(px, py, 70.0f, 56.0f, 8.0f);
				body = mix_rgba(body, red, cover);
				cover = circle_coverage(px, py, 98.0f, 56.0f, 8.0f);
				body = mix_rgba(body, yellow, cover);
				cover = circle_coverage(px, py, 126.0f, 56.0f, 8.0f);
				body = mix_rgba(body, green, cover);

				body.a = body_coverage;
				composite(&out, body);
			}

			pixels[(y * TEX_WIDTH + x) * 4 + 0] =
			    (unsigned char)(clampf(out.r, 0.0f, 1.0f) * 255.0f);
			pixels[(y * TEX_WIDTH + x) * 4 + 1] =
			    (unsigned char)(clampf(out.g, 0.0f, 1.0f) * 255.0f);
			pixels[(y * TEX_WIDTH + x) * 4 + 2] =
			    (unsigned char)(clampf(out.b, 0.0f, 1.0f) * 255.0f);
			pixels[(y * TEX_WIDTH + x) * 4 + 3] =
			    (unsigned char)(clampf(out.a, 0.0f, 1.0f) * 255.0f);
		}
	}
}

/* ------------------------------------------------------------------------- */
/* output                                                                    */
/* ------------------------------------------------------------------------- */

static void
write_ppm(const mtl_texture_t *texture, const char *path)
{
	const unsigned char *bytes =
	    (const unsigned char *)mtl_texture_contents((mtl_texture_t *)texture);
	FILE *file;
	int x, y;

	file = fopen(path, "wb");
	if (file == NULL) {
		fprintf(stderr, "cannot write %s\n", path);
		return;
	}

	fprintf(file, "P6\n%u %u\n255\n", (unsigned)FRAME_WIDTH,
	    (unsigned)FRAME_HEIGHT);
	for (y = 0; y < FRAME_HEIGHT; y++) {
		for (x = 0; x < FRAME_WIDTH; x++) {
			const unsigned char *texel =
			    bytes + (y * FRAME_WIDTH + x) * 4;

			/* memory order is B,G,R,A */
			fputc(texel[2], file);
			fputc(texel[1], file);
			fputc(texel[0], file);
		}
	}
	fclose(file);
	printf("wrote %s\n", path);
}

typedef struct {
	const char *path;
} present_context;

static void
on_present(mtl_texture_t *drawable, void *context)
{
	present_context *present = (present_context *)context;

	if (present == NULL) {
		return;
	}
	write_ppm(drawable, present->path);
}

/* ------------------------------------------------------------------------- */
/* scene                                                                     */
/* ------------------------------------------------------------------------- */

typedef struct {
	mtl_device_t *device;
	mtl_command_queue_t *queue;
	mtl_texture_t *drawable;
	mtl_texture_t *window_texture;
	mtl_sampler_t *sampler;
	mtl_buffer_t *background;
	mtl_buffer_t *window_positions;
	mtl_buffer_t *window_uvs;
	mtl_render_pipeline_t *pipeline_background;
	mtl_render_pipeline_t *pipeline_window;
	mtl_float4 tint;
} window_scene;

static int
window_scene_init(window_scene *scene)
{
	mtl_texture_descriptor color_descriptor;
	mtl_library_t *library;
	mtl_render_pipeline_descriptor pipeline_descriptor;
	mtl_sampler_descriptor sampler_descriptor;
	unsigned char *window_pixels;

	memset(scene, 0, sizeof(*scene));
	scene->tint = mtl_make_float4(1.0f, 1.0f, 1.0f, 1.0f);

	scene->device = mtl_device_create();
	if (scene->device == NULL) {
		fprintf(stderr, "no device\n");
		return -1;
	}
	printf("device: %s\n", mtl_device_name(scene->device));

	color_descriptor.pixel_format = MTLPixelFormatBGRA8Unorm;
	color_descriptor.width = FRAME_WIDTH;
	color_descriptor.height = FRAME_HEIGHT;
	color_descriptor.depth = 1;
	color_descriptor.usage = MTLTextureUsageRenderTarget |
	    MTLTextureUsageShaderRead;
	color_descriptor.storage_mode = MTLResourceStorageModeShared;
	scene->drawable = mtl_device_new_texture(scene->device,
	    &color_descriptor);

	window_pixels = (unsigned char *)malloc(TEX_WIDTH * TEX_HEIGHT * 4);
	if (window_pixels == NULL) {
		fprintf(stderr, "out of memory\n");
		return -1;
	}
	make_window_texture(window_pixels);
	{
		mtl_texture_descriptor descriptor;

		descriptor.pixel_format = MTLPixelFormatRGBA8Unorm;
		descriptor.width = TEX_WIDTH;
		descriptor.height = TEX_HEIGHT;
		descriptor.depth = 1;
		descriptor.usage = MTLTextureUsageShaderRead;
		descriptor.storage_mode = MTLResourceStorageModeShared;
		scene->window_texture = mtl_device_new_texture(scene->device,
		    &descriptor);
		mtl_texture_replace_region(scene->window_texture,
		    MTLRegionMake2D(0, 0, TEX_WIDTH, TEX_HEIGHT), window_pixels,
		    TEX_WIDTH * 4);
	}
	free(window_pixels);

	library = mtl_device_new_library(scene->device);
	mtl_library_add_function(library, "vs_colored", vs_colored);
	mtl_library_add_function(library, "vs_textured", vs_textured);
	mtl_library_add_fragment_function(library, "fs_varying", fs_varying);
	mtl_library_add_fragment_function(library, "fs_textured", fs_textured);

	memset(&pipeline_descriptor, 0, sizeof(pipeline_descriptor));
	pipeline_descriptor.color_attachment_format = MTLPixelFormatBGRA8Unorm;
	pipeline_descriptor.depth_attachment_format = MTLPixelFormatInvalid;
	pipeline_descriptor.color_attachment.write_mask = MTLColorWriteMaskAll;

	pipeline_descriptor.vertex_function = mtl_library_vertex_function(library,
	    "vs_colored");
	pipeline_descriptor.fragment_function = mtl_library_fragment_function(library,
	    "fs_varying");
	scene->pipeline_background = mtl_device_new_render_pipeline(scene->device,
	    &pipeline_descriptor);

	pipeline_descriptor.vertex_function = mtl_library_vertex_function(library,
	    "vs_textured");
	pipeline_descriptor.fragment_function = mtl_library_fragment_function(library,
	    "fs_textured");
	pipeline_descriptor.color_attachment.blending_enabled = 1;
	pipeline_descriptor.color_attachment.source_rgb = MTLBlendFactorSourceAlpha;
	pipeline_descriptor.color_attachment.destination_rgb =
	    MTLBlendFactorOneMinusSourceAlpha;
	pipeline_descriptor.color_attachment.operation_rgb = MTLBlendOperationAdd;
	pipeline_descriptor.color_attachment.source_alpha = MTLBlendFactorOne;
	pipeline_descriptor.color_attachment.destination_alpha =
	    MTLBlendFactorOneMinusSourceAlpha;
	pipeline_descriptor.color_attachment.operation_alpha = MTLBlendOperationAdd;
	scene->pipeline_window = mtl_device_new_render_pipeline(scene->device,
	    &pipeline_descriptor);

	sampler_descriptor.min_filter = MTLSamplerMinMagFilterLinear;
	sampler_descriptor.mag_filter = MTLSamplerMinMagFilterLinear;
	sampler_descriptor.address_s = MTLSamplerAddressModeClampToEdge;
	sampler_descriptor.address_t = MTLSamplerAddressModeClampToEdge;
	scene->sampler = mtl_device_new_sampler(scene->device,
	    &sampler_descriptor);

	scene->background = mtl_device_new_buffer(scene->device, 8 * 16);
	scene->window_positions = mtl_device_new_buffer(scene->device, 4 * 16);
	scene->window_uvs = mtl_device_new_buffer(scene->device, 4 * 8);

	{
		float positions[4][4] = {
			{ -1.0f, -1.0f, 0.9f, 1.0f },
			{  1.0f, -1.0f, 0.9f, 1.0f },
			{ -1.0f,  1.0f, 0.9f, 1.0f },
			{  1.0f,  1.0f, 0.9f, 1.0f },
		};
		float colors[4][4] = {
			{ 0.045f, 0.055f, 0.085f, 1.0f },
			{ 0.045f, 0.055f, 0.085f, 1.0f },
			{ 0.120f, 0.145f, 0.215f, 1.0f },
			{ 0.120f, 0.145f, 0.215f, 1.0f },
		};
		unsigned char *bytes =
		    (unsigned char *)mtl_buffer_contents(scene->background);

		memcpy(bytes, positions, sizeof(positions));
		memcpy(bytes + 4 * 16, colors, sizeof(colors));
	}

	{
		float uvs[4][2] = {
			{ 0.0f, 1.0f },
			{ 1.0f, 1.0f },
			{ 0.0f, 0.0f },
			{ 1.0f, 0.0f },
		};

		memcpy(mtl_buffer_contents(scene->window_uvs), uvs,
		    sizeof(uvs));
	}

	scene->queue = mtl_device_new_command_queue(scene->device);
	return 0;
}

/* Render one frame; offset is in screen pixels (positive x right, y down). */
static int
window_scene_draw(window_scene *scene, float offset_x_px, float offset_y_px)
{
	mtl_command_buffer_t *command_buffer;
	mtl_render_pass_descriptor pass;
	mtl_render_encoder_t *encoder;
	float dx = offset_x_px / (float)(FRAME_WIDTH / 2);
	float dy = -offset_y_px / (float)(FRAME_HEIGHT / 2);
	float positions[4][4] = {
		{ -0.60f + dx, -0.60f + dy, 0.2f, 1.0f },
		{  0.60f + dx, -0.60f + dy, 0.2f, 1.0f },
		{ -0.60f + dx,  0.60f + dy, 0.2f, 1.0f },
		{  0.60f + dx,  0.60f + dy, 0.2f, 1.0f },
	};

	memcpy(mtl_buffer_contents(scene->window_positions), positions,
	    sizeof(positions));

	command_buffer = mtl_command_queue_command_buffer(scene->queue);

	memset(&pass, 0, sizeof(pass));
	pass.color_attachment = scene->drawable;
	pass.depth_attachment = NULL;
	pass.color_load_action = MTLLoadActionClear;
	pass.color_store_action = MTLStoreActionStore;
	pass.clear_color = mtl_make_float4(0.02f, 0.02f, 0.03f, 1.0f);

	encoder = mtl_command_buffer_render_encoder(command_buffer, &pass);
	if (encoder == NULL) {
		fprintf(stderr, "cannot create render encoder\n");
		return -1;
	}

	mtl_render_encoder_set_pipeline(encoder, scene->pipeline_background);
	mtl_render_encoder_set_vertex_buffer(encoder, 0, scene->background, 0);
	mtl_render_encoder_set_vertex_buffer(encoder, 1, scene->background,
	    4 * 16);
	mtl_render_encoder_draw_primitives(encoder, MTLPrimitiveTypeTriangleStrip,
	    0, 4);

	mtl_render_encoder_set_pipeline(encoder, scene->pipeline_window);
	mtl_render_encoder_set_vertex_buffer(encoder, 0, scene->window_positions,
	    0);
	mtl_render_encoder_set_vertex_buffer(encoder, 1, scene->window_uvs, 0);
	mtl_render_encoder_set_fragment_texture(encoder, 0,
	    scene->window_texture);
	mtl_render_encoder_set_fragment_sampler_state(encoder, 0, scene->sampler);
	mtl_render_encoder_set_fragment_bytes(encoder, 0, &scene->tint,
	    sizeof(scene->tint));
	mtl_render_encoder_draw_primitives(encoder, MTLPrimitiveTypeTriangleStrip,
	    0, 4);

	mtl_render_encoder_end_encoding(encoder);

	mtl_command_buffer_present(command_buffer, scene->drawable);
	mtl_command_buffer_commit(command_buffer);
	mtl_command_buffer_wait_until_completed(command_buffer);
	mtl_command_buffer_release(command_buffer);
	return 0;
}

/* Self-check: the background is dark, the window body is light.  Count
 * bright pixels and verify the centre/corner, so a blank frame or an
 * all-background frame fails the harness. */
static int
window_self_check(window_scene *scene)
{
	uint32_t *drawable_pixels =
	    (uint32_t *)mtl_texture_contents(scene->drawable);
	unsigned long bright_pixels = 0;
	mtl_device_statistics statistics;
	int center_bright, corner_dark;
	int x, y;

	for (y = 0; y < FRAME_HEIGHT; y++) {
		for (x = 0; x < FRAME_WIDTH; x++) {
			uint32_t p = drawable_pixels[y * FRAME_WIDTH + x];
			unsigned int r = (p >> 16) & 0xff;
			unsigned int g = (p >> 8) & 0xff;
			unsigned int b = p & 0xff;

			if (r + g + b > 3 * 160) {
				bright_pixels++;
			}
		}
	}

	{
		uint32_t center = drawable_pixels[(FRAME_HEIGHT / 2) *
		    FRAME_WIDTH + FRAME_WIDTH / 2];
		uint32_t corner = drawable_pixels[8 * FRAME_WIDTH + 8];
		unsigned int cr = (center >> 16) & 0xff;
		unsigned int cg = (center >> 8) & 0xff;
		unsigned int cb = center & 0xff;
		unsigned int kr = (corner >> 16) & 0xff;
		unsigned int kg = (corner >> 8) & 0xff;
		unsigned int kb = corner & 0xff;

		center_bright = (cr + cg + cb) > 3 * 160;
		corner_dark = (kr + kg + kb) < 3 * 100;
	}

	mtl_device_get_statistics(scene->device, &statistics);
	printf("draw calls %lu, triangles %lu, fragments %lu\n",
	    statistics.draw_calls, statistics.triangles, statistics.fragments);
	printf("bright pixels %lu (%.1f%%), centre=%s, corner=%s\n",
	    bright_pixels,
	    100.0 * (double)bright_pixels / (FRAME_WIDTH * FRAME_HEIGHT),
	    center_bright ? "window" : "background",
	    corner_dark ? "background" : "unexpected");

	if (bright_pixels < (unsigned long)(FRAME_WIDTH * FRAME_HEIGHT / 10) ||
	    !center_bright || !corner_dark) {
		fprintf(stderr, "window fallback render failed self-check\n");
		return -1;
	}
	return 0;
}

#ifdef USE_SDL2

typedef struct {
	SDL_Texture *texture;
	int presented;
} sdl_present_context;

static void
sdl_on_present(mtl_texture_t *drawable, void *context)
{
	sdl_present_context *present = (sdl_present_context *)context;
	const void *pixels = mtl_texture_contents(drawable);

	if (present == NULL || present->texture == NULL || pixels == NULL) {
		return;
	}
	if (SDL_UpdateTexture(present->texture, NULL, pixels,
	    FRAME_WIDTH * 4) != 0) {
		fprintf(stderr, "SDL_UpdateTexture failed: %s\n", SDL_GetError());
		return;
	}
	present->presented++;
}

static int
run_sdl(window_scene *scene, int max_frames, int animate)
{
	SDL_Window *window;
	SDL_Renderer *renderer;
	SDL_Texture *texture;
	sdl_present_context present;
	SDL_DisplayMode mode;
	Uint32 start;
	int win_w = FRAME_WIDTH;
	int win_h = FRAME_HEIGHT;
	int frame = 0;
	int checked = 0;
	int failed = 0;
	int running = 1;

	SDL_SetMainReady();
	if (SDL_Init(SDL_INIT_VIDEO) != 0) {
		fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
		fprintf(stderr, "Use --ppm <file> for offscreen rendering.\n");
		return 1;
	}
	if (SDL_GetDesktopDisplayMode(0, &mode) == 0) {
		int max_w = mode.w * 4 / 5;
		int max_h = mode.h * 4 / 5;

		if (win_w > max_w) {
			win_h = win_h * max_w / win_w;
			win_w = max_w;
		}
		if (win_h > max_h) {
			win_w = win_w * max_h / win_h;
			win_h = max_h;
		}
	}

	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "1");
	window = SDL_CreateWindow(
	    "DarwinOS - Metal Software Fallback (ESC/Q to quit)",
	    SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, win_w, win_h,
	    SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
	if (window == NULL) {
		fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
		SDL_Quit();
		return 1;
	}
	renderer = SDL_CreateRenderer(window, -1,
	    SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
	if (renderer == NULL) {
		renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
	}
	if (renderer == NULL) {
		fprintf(stderr, "SDL_CreateRenderer failed: %s\n", SDL_GetError());
		SDL_DestroyWindow(window);
		SDL_Quit();
		return 1;
	}
	SDL_RenderSetLogicalSize(renderer, FRAME_WIDTH, FRAME_HEIGHT);
	texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888,
	    SDL_TEXTUREACCESS_STREAMING, FRAME_WIDTH, FRAME_HEIGHT);
	if (texture == NULL) {
		fprintf(stderr, "SDL_CreateTexture failed: %s\n", SDL_GetError());
		SDL_DestroyRenderer(renderer);
		SDL_DestroyWindow(window);
		SDL_Quit();
		return 1;
	}
	memset(&present, 0, sizeof(present));
	present.texture = texture;
	mtl_set_present_handler(sdl_on_present, &present);
	printf("SDL window %dx%d, video driver: %s\n", win_w, win_h,
	    SDL_GetCurrentVideoDriver());
	fflush(stdout);

	start = SDL_GetTicks();
	while (running) {
		SDL_Event event;
		float ox = 0.0f;
		float oy = 0.0f;

		while (SDL_PollEvent(&event)) {
			if (event.type == SDL_QUIT) {
				running = 0;
			} else if (event.type == SDL_KEYDOWN) {
				SDL_Keycode key = event.key.keysym.sym;

				if (key == SDLK_ESCAPE || key == SDLK_q) {
					running = 0;
				}
			}
		}
		if (!running) {
			break;
		}

		if (animate) {
			double t = (double)(SDL_GetTicks() - start) / 1000.0;

			ox = 14.0f * (float)sin(t * 0.9);
			oy = 8.0f * (float)sin(t * 1.3);
		}
		if (window_scene_draw(scene, ox, oy) != 0) {
			failed = 1;
			break;
		}
		if (!checked) {
			if (window_self_check(scene) != 0) {
				failed = 1;
				break;
			}
			checked = 1;
		}
		SDL_RenderClear(renderer);
		SDL_RenderCopy(renderer, texture, NULL, NULL);
		SDL_RenderPresent(renderer);
		frame++;
		if (max_frames > 0 && frame >= max_frames) {
			break;
		}

		/* ~60 fps pacing; harmless when the driver already vsyncs */
		{
			Uint32 target = start + (Uint32)((unsigned long)frame * 1000UL / 60UL);
			Uint32 now = SDL_GetTicks();

			if (now < target) {
				SDL_Delay(target - now);
			}
		}
	}

	printf("SDL frames presented %d\n", present.presented);
	if (!failed && frame > 0 && present.presented < frame) {
		fprintf(stderr, "present handler missed frames: %d of %d\n",
		    present.presented, frame);
		failed = 1;
	}
	SDL_DestroyTexture(texture);
	SDL_DestroyRenderer(renderer);
	SDL_DestroyWindow(window);
	SDL_Quit();
	return failed ? 1 : 0;
}

#endif /* USE_SDL2 */

/* ------------------------------------------------------------------------- */
/* main                                                                      */
/* ------------------------------------------------------------------------- */

int
main(int argc, char **argv)
{
	window_scene scene;
	present_context present;
	const char *ppm_path = "build/window.ppm";
	int ppm_mode = 0;
#ifdef USE_SDL2
	int max_frames = 0;
	int animate = 1;
	int i;

	for (i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--ppm") == 0 && i + 1 < argc) {
			ppm_path = argv[++i];
			ppm_mode = 1;
		} else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
			max_frames = atoi(argv[++i]);
		} else if (strcmp(argv[i], "--static") == 0) {
			animate = 0;
		} else if (strcmp(argv[i], "--help") == 0 ||
		    strcmp(argv[i], "-h") == 0) {
			printf("usage: %s [--ppm <file>] [--frames N] [--static]\n",
			    argv[0]);
			printf("  (no args)     open an SDL2 window (ESC/Q quits)\n");
			printf("  --ppm <file>  render one frame offscreen to a PPM\n");
			printf("  --frames N    quit after N presented frames\n");
			printf("  --static      disable the floating animation\n");
			return 0;
		} else if (argv[i][0] != '-') {
			ppm_path = argv[i];
			ppm_mode = 1;
		} else {
			fprintf(stderr, "unknown option: %s\n", argv[i]);
			return 1;
		}
	}
#else
	if (argc > 1) {
		ppm_path = argv[1];
	}
	ppm_mode = 1;
#endif
	(void)ppm_mode;

	if (window_scene_init(&scene) != 0) {
		return 1;
	}

#ifdef USE_SDL2
	if (!ppm_mode) {
		return run_sdl(&scene, max_frames, animate);
	}
#endif

	present.path = ppm_path;
	mtl_set_present_handler(on_present, &present);
	if (window_scene_draw(&scene, 0.0f, 0.0f) != 0) {
		return 1;
	}
	return window_self_check(&scene) == 0 ? 0 : 1;
}
