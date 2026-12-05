// Grass draw: `grass_draw_vertices` draws the tufts that grass.c builds each frame. With the
// `grass_soft_edges` setting, `grass_draw_soft_edges` then blends their soft edges in a second
// pass. Each pass saves the game's Direct3D states, sets the states of the grass draw, and
// restores the saved states after the draw. Addresses are code and data addresses in gc.exe.

#include <math.h>
#include <stdbool.h>
#include <windows.h>
#include <d3d.h>

#include "profiler.h"
#include "game_object.h"
#include "grass_draw.h"
#include "screen_scale.h"

// The game binds a texture through slot 1 of the texture vtable, as its terrain draw does
// (0x43c3de). The bind also updates the game's record of the last bound texture (0x6b08d8).
// After a direct `SetTexture` call, that record would be wrong, and the game would skip its next
// bind of the recorded texture.
#define TEXTURE_BIND_SLOT 1
#define POINTER_BYTES 4

// Without soft edges, texture pixels with an alpha below `ALPHA_REFERENCE` (out of 255) are not
// drawn.
#define ALPHA_REFERENCE 0x60
// With soft edges at full `grass_edge_softness`, the solid pass draws only the nearly opaque
// pixels and writes their depth. The edge pass then blends the pixels below this alpha over the
// scene, without depth writes. A solid pass at `ALPHA_REFERENCE` would leave a step from full
// cover to less than 38 % cover at the tuft outline. Lower softness values move the solid pass
// alpha reference toward `ALPHA_REFERENCE` (`find_solid_alpha_reference`).
#define SOFT_SOLID_ALPHA_REFERENCE 0xc0
#define MAX_ALPHA 0xff
#define ALPHA_SHIFT 24        // bit position of the alpha byte in a D3D color
// Length of the arrays that save the game's render states. It fits both render state lists.
#define MAX_PASS_STATES 8

// Each tuft is drawn as 2 indexed triangles, in batches of whole tufts that do not exceed the
// `DrawIndexedPrimitive` limit `D3DMAXNUMVERTICES`. `GRASS_VERTEX_FORMAT` is the `GrassVertex`
// layout.
#define TUFT_INDICES 6
#define BATCH_TUFTS (D3DMAXNUMVERTICES / TUFT_VERTICES)
#define GRASS_VERTEX_FORMAT (D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR | D3DFVF_TEX1)
// The `world_to_clip` matrix and the Direct3D matrices hold 4 rows of 4 entries, row after row.
// Direct3D multiplies a row vector by them, and column 3 gives the clip `w`.
#define MATRIX_SIDE 4
#define MATRIX_W_COLUMN 3

// Render state or texture stage state that the grass draw sets, and its value.
typedef struct {
    D3DRENDERSTATETYPE state;
    DWORD value;
} RenderStateValue;

typedef struct {
    DWORD stage;
    D3DTEXTURESTAGESTATETYPE type;
    DWORD value;
} StageStateValue;

typedef void(THISCALL *BindTextureFunction)(void *texture);

// Render states of the solid pass: a depth test and depth writes, no blending, and both faces of
// each tuft. The alpha test drops the transparent texture pixels around the grass; without it,
// they would write depth and hide what lies behind them. `draw_grass_pass` sets the alpha
// reference. It depends on the `grass_soft_edges` and `grass_edge_softness` settings.
// `D3DRENDERSTATE_ZENABLE` keeps the game's value: if the game uses a W buffer, a Z buffer
// setting would not match its depth values.
static const RenderStateValue GRASS_RENDER_STATES[] = {
    {
        .state = D3DRENDERSTATE_ZWRITEENABLE,
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_ZFUNC,
        .value = D3DCMP_LESSEQUAL,
    },
    {
        .state = D3DRENDERSTATE_ALPHABLENDENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_ALPHATESTENABLE,
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_ALPHAFUNC,
        .value = D3DCMP_GREATEREQUAL,
    },
    {
        .state = D3DRENDERSTATE_CULLMODE,
        .value = D3DCULL_NONE,
    },
};
#define GRASS_RENDER_STATE_COUNT \
    ((int)(sizeof GRASS_RENDER_STATES / sizeof GRASS_RENDER_STATES[0]))

// Render states of the soft edge pass: a depth test, alpha blending, and both faces of each tuft.
// The alpha test keeps only the pixels that the solid pass dropped, those with an alpha below its
// alpha reference, and the pass scales their alpha by `grass_edge_softness`. Depth writes are off;
// otherwise, a faint edge pixel would hide the edges of tufts behind it that the pass draws later.
// The transparent texels of the W_WEEDS_02 texture are bluish, not black, and texture filtering
// could mix that color into the edges.
static const RenderStateValue EDGE_RENDER_STATES[] = {
    {
        .state = D3DRENDERSTATE_ZWRITEENABLE,
        .value = FALSE,
    },
    {
        .state = D3DRENDERSTATE_ZFUNC,
        .value = D3DCMP_LESSEQUAL,
    },
    {
        .state = D3DRENDERSTATE_ALPHABLENDENABLE,
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_SRCBLEND,
        .value = D3DBLEND_SRCALPHA,
    },
    {
        .state = D3DRENDERSTATE_DESTBLEND,
        .value = D3DBLEND_INVSRCALPHA,
    },
    {
        .state = D3DRENDERSTATE_ALPHATESTENABLE,
        .value = TRUE,
    },
    {
        .state = D3DRENDERSTATE_ALPHAFUNC,
        .value = D3DCMP_LESS,
    },
    {
        .state = D3DRENDERSTATE_CULLMODE,
        .value = D3DCULL_NONE,
    },
};
#define EDGE_RENDER_STATE_COUNT ((int)(sizeof EDGE_RENDER_STATES / sizeof EDGE_RENDER_STATES[0]))
_Static_assert(EDGE_RENDER_STATE_COUNT <= MAX_PASS_STATES, "pass state count");
_Static_assert(GRASS_RENDER_STATE_COUNT <= MAX_PASS_STATES, "pass state count");

// Texture stages of the grass draw: the texture color times the vertex tint, the texture alpha
// times the alpha of the texture factor that `draw_grass_pass` sets, and stage 1 off.
static const StageStateValue GRASS_STAGE_STATES[] = {
    {
        .stage = 0,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_MODULATE2X,
    },
    {
        .stage = 0,
        .type = D3DTSS_COLORARG1,
        .value = D3DTA_TEXTURE,
    },
    {
        .stage = 0,
        .type = D3DTSS_COLORARG2,
        .value = D3DTA_DIFFUSE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_MODULATE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAARG1,
        .value = D3DTA_TEXTURE,
    },
    {
        .stage = 0,
        .type = D3DTSS_ALPHAARG2,
        .value = D3DTA_TFACTOR,
    },
    {
        .stage = 1,
        .type = D3DTSS_COLOROP,
        .value = D3DTOP_DISABLE,
    },
    {
        .stage = 1,
        .type = D3DTSS_ALPHAOP,
        .value = D3DTOP_DISABLE,
    },
};
#define GRASS_STAGE_STATE_COUNT ((int)(sizeof GRASS_STAGE_STATES / sizeof GRASS_STAGE_STATES[0]))

// With `grass_trilinear`, the grass texture is filtered linearly within and between its mipmap
// levels, whatever filters the game left set. With the game's filters, far grass could shimmer.
static const StageStateValue TRILINEAR_STAGE_STATES[] = {
    {
        .stage = 0,
        .type = D3DTSS_MAGFILTER,
        .value = D3DTFG_LINEAR,
    },
    {
        .stage = 0,
        .type = D3DTSS_MINFILTER,
        .value = D3DTFN_LINEAR,
    },
    {
        .stage = 0,
        .type = D3DTSS_MIPFILTER,
        .value = D3DTFP_LINEAR,
    },
};
#define TRILINEAR_STAGE_STATE_COUNT                                                               \
    ((int)(sizeof TRILINEAR_STAGE_STATES / sizeof TRILINEAR_STAGE_STATES[0]))

// Triangle indices of one batch, built on the first draw. Every batch shares them.
static WORD tuft_indices[BATCH_TUFTS * TUFT_INDICES];
static bool is_tuft_index_built;


// `build_tuft_indices` fills `tuft_indices` with two triangles for each tuft of a batch. Each
// tuft has its vertices in the order that `grass_add_tuft` (grass.c) writes them: bottom left,
// bottom right, top left and top right.
static void build_tuft_indices(void) {
    const WORD QUAD_CORNERS[TUFT_INDICES] = {0, 1, 2, 2, 1, 3};
    for (int tuft_index = 0; tuft_index < BATCH_TUFTS; tuft_index++) {
        for (int corner_index = 0; corner_index < TUFT_INDICES; corner_index++) {
            int vertex_index = tuft_index * TUFT_VERTICES + QUAD_CORNERS[corner_index];
            tuft_indices[tuft_index * TUFT_INDICES + corner_index] = (WORD)vertex_index;
        }
    }
    is_tuft_index_built = true;
}


// `set_grass_states` saves the game's render states and texture stage states into the given
// arrays, then sets the states of the grass draw. The texture is left to the game's texture bind
// (see `bind_game_texture`).
static void set_stage_states(IDirect3DDevice7 *device, const StageStateValue *stage_states,
                             int stage_state_count, DWORD *saved_stage_states) {
    for (int state_index = 0; state_index < stage_state_count; state_index++) {
        const StageStateValue *setting = &stage_states[state_index];
        device->lpVtbl->GetTextureStageState(device, setting->stage, setting->type,
                                             &saved_stage_states[state_index]);
        device->lpVtbl->SetTextureStageState(device, setting->stage, setting->type,
                                             setting->value);
    }
}


static void restore_stage_states(IDirect3DDevice7 *device, const StageStateValue *stage_states,
                                 int stage_state_count, const DWORD *saved_stage_states) {
    for (int state_index = stage_state_count - 1; state_index >= 0; state_index--) {
        const StageStateValue *setting = &stage_states[state_index];
        device->lpVtbl->SetTextureStageState(device, setting->stage, setting->type,
                                             saved_stage_states[state_index]);
    }
}


static void set_grass_states(IDirect3DDevice7 *device, const RenderStateValue *render_states,
                             int render_state_count, DWORD *saved_render_states,
                             DWORD *saved_stage_states) {
    for (int state_index = 0; state_index < render_state_count; state_index++) {
        const RenderStateValue *setting = &render_states[state_index];
        device->lpVtbl->GetRenderState(device, setting->state, &saved_render_states[state_index]);
        device->lpVtbl->SetRenderState(device, setting->state, setting->value);
    }
    set_stage_states(device, GRASS_STAGE_STATES, GRASS_STAGE_STATE_COUNT, saved_stage_states);
}


// `restore_game_states` puts back the states that `set_grass_states` saved, in the reverse order.
static void restore_game_states(IDirect3DDevice7 *device, const RenderStateValue *render_states,
                                int render_state_count, const DWORD *saved_render_states,
                                const DWORD *saved_stage_states) {
    restore_stage_states(device, GRASS_STAGE_STATES, GRASS_STAGE_STATE_COUNT, saved_stage_states);
    for (int state_index = render_state_count - 1; state_index >= 0; state_index--) {
        device->lpVtbl->SetRenderState(device, render_states[state_index].state,
                                       saved_render_states[state_index]);
    }
}


// `bind_game_texture` binds the game texture `texture` through the bind slot of its vtable. The
// bind slot keeps the game's record of the last bound texture right.
static void bind_game_texture(void *texture) {
    const void *vtable = gc_read_pointer(texture, 0);
    BindTextureFunction bind = gc_read_pointer(vtable, TEXTURE_BIND_SLOT * POINTER_BYTES);
    bind(texture);
}


// `build_grass_projection` writes to `projection` the `world_to_clip` matrix of `scene` with new
// x and y columns. Direct3D then puts each world point at the screen pixel of the game's
// projection in `viewport`, with the game's z and w.
static void build_grass_projection(const SceneView *scene, const D3DVIEWPORT7 *viewport,
                                   D3DMATRIX *projection) {
    // Direct3D maps x / w from -1 to 1 onto the viewport width, and y / w from 1 to -1 onto its
    // height, top to bottom. The screen scales and offsets of `scene` are in screen pixels, like
    // the viewport that `GetViewport` returns.
    float width = (float)viewport->dwWidth;
    float height = (float)viewport->dwHeight;
    float x_factor = 2 * scene->x_scale / width;
    float x_shift = 2 * (scene->x_offset - (float)viewport->dwX) / width - 1;
    float y_factor = -2 * scene->y_scale / height;
    float y_shift = 1 - 2 * (scene->y_offset - (float)viewport->dwY) / height;

    // In each row, the new x entry is `x_factor` x + `x_shift` w, and the same for y; the z and
    // w entries stay the game's.
    float result[MATRIX_SIDE * MATRIX_SIDE];
    for (int row = 0; row < MATRIX_SIDE; row++) {
        const float *source = &scene->world_to_clip[row * MATRIX_SIDE];
        float *target = &result[row * MATRIX_SIDE];
        target[0] = source[0] * x_factor + source[MATRIX_W_COLUMN] * x_shift;
        target[1] = source[1] * y_factor + source[MATRIX_W_COLUMN] * y_shift;
        target[2] = source[2];
        target[3] = source[MATRIX_W_COLUMN];
    }
    memcpy(projection, result, sizeof result);
}


// `grass_set_transform_states` saves into `saved` the game viewport and the render states that it
// changes, then sets the viewport, states and transforms that draw world points with the camera
// of `scene`.
void grass_set_transform_states(IDirect3DDevice7 *device, const SceneView *scene,
                                SavedTransformStates *saved) {
    device->lpVtbl->GetViewport(device, &saved->viewport);
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_LIGHTING, &saved->lighting);
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_FOGVERTEXMODE, &saved->fog_vertex_mode);
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_CLIPPING, &saved->clipping);

    // The depth range from 0 to `depth_scale` gives the game's depth, `depth_scale` z / w.
    D3DVIEWPORT7 grass_viewport = saved->viewport;
    grass_viewport.dvMinZ = 0;
    grass_viewport.dvMaxZ = scene->depth_scale;

    // With untransformed vertices, Direct3D lighting would replace the vertex colors, and a fog
    // vertex mode would replace the fog color of each vertex with a fog from the camera depth.
    // Without clipping, the triangles that cross the near plane would be drawn wrong. The
    // transforms stay set afterward; the game draws screen-space vertices, and those skip them.
    D3DMATRIX identity;
    D3DMATRIX projection;
    float identity_values[MATRIX_SIDE * MATRIX_SIDE] = {1, 0, 0, 0, 0, 1, 0, 0,
                                                        0, 0, 1, 0, 0, 0, 0, 1};
    memcpy(&identity, identity_values, sizeof identity);
    build_grass_projection(scene, &saved->viewport, &projection);
    device->lpVtbl->SetViewport(device, &grass_viewport);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_LIGHTING, FALSE);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_CLIPPING, TRUE);
    device->lpVtbl->SetTransform(device, D3DTRANSFORMSTATE_WORLD, &identity);
    device->lpVtbl->SetTransform(device, D3DTRANSFORMSTATE_VIEW, &identity);
    device->lpVtbl->SetTransform(device, D3DTRANSFORMSTATE_PROJECTION, &projection);
}


// `grass_restore_transform_states` puts back the game viewport and render states that
// `grass_set_transform_states` saved in `saved`.
void grass_restore_transform_states(IDirect3DDevice7 *device, SavedTransformStates *saved) {
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_LIGHTING, saved->lighting);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_FOGVERTEXMODE, saved->fog_vertex_mode);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_CLIPPING, saved->clipping);
    device->lpVtbl->SetViewport(device, &saved->viewport);

    // The screen scale hooks (screen_scale.c) are written back after each hooked call, but most
    // device calls of the grass draw, such as `SetRenderState`, are not hooked. The Direct3D
    // runtime can replace the hooked methods during those calls; the game's next draws would then
    // not be scaled.
    screen_scale_keep_device_hooks();
}


// `draw_grass_pass` draws the vertex slices one after another, each in batches of whole tufts,
// with the render states `render_states` and the alpha reference `alpha_reference`. It sets them
// with `set_grass_states` and `grass_set_transform_states` before the draw, and puts back the
// game's states after it. `alpha_factor` (0 to 255) scales the texture alpha before the alpha test
// and the blend. The profiler (profiler.c) gets the summed time of the draw calls in
// `call_section`, and the slowest call in `slowest_section`.
static void draw_grass_pass(IDirect3DDevice7 *device, void *texture, const GrassDrawStyle *style,
                            const RenderStateValue *render_states, int render_state_count,
                            DWORD alpha_reference, DWORD alpha_factor,
                            const GrassVertexSlice *slices, int slice_count,
                            ProfileSection call_section, ProfileSection slowest_section) {
    if (!is_tuft_index_built)
        build_tuft_indices();
    const D3DCOLOR *fog_color = style->fog_color;
    bool is_trilinear = style->is_trilinear;
    DWORD saved_render_states[MAX_PASS_STATES];
    DWORD saved_stage_states[GRASS_STAGE_STATE_COUNT];
    DWORD saved_filter_states[TRILINEAR_STAGE_STATE_COUNT];
    DWORD saved_mip_bias = 0;
    set_grass_states(device, render_states, render_state_count, saved_render_states,
                     saved_stage_states);
    SavedTransformStates saved_transform_states;
    grass_set_transform_states(device, style->scene, &saved_transform_states);

    // The mip bias of the `grass_mip_bias` setting is set only with the trilinear filtering; with
    // the game's filters, the game's bias stays.
    if (is_trilinear) {
        set_stage_states(device, TRILINEAR_STAGE_STATES, TRILINEAR_STAGE_STATE_COUNT,
                         saved_filter_states);
        DWORD mip_bias_bits;
        memcpy(&mip_bias_bits, &style->mip_bias, sizeof mip_bias_bits);
        device->lpVtbl->GetTextureStageState(device, 0, D3DTSS_MIPMAPLODBIAS, &saved_mip_bias);
        device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_MIPMAPLODBIAS, mip_bias_bits);
    }

    // The fog color, alpha reference, and texture factor are set apart from the render state
    // lists: grass.c reads the fog color from the camera, and the alpha reference and the factor
    // of each pass depend on the `grass_soft_edges` and `grass_edge_softness` settings.
    DWORD saved_fog_color = 0;
    DWORD saved_alpha_reference = 0;
    DWORD saved_texture_factor = 0;
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_FOGCOLOR, &saved_fog_color);
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_ALPHAREF, &saved_alpha_reference);
    device->lpVtbl->GetRenderState(device, D3DRENDERSTATE_TEXTUREFACTOR, &saved_texture_factor);
    if (fog_color)
        device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_FOGCOLOR, *fog_color);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_ALPHAREF, alpha_reference);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_TEXTUREFACTOR,
                                   alpha_factor << ALPHA_SHIFT);
    bind_game_texture(texture);

    // Every batch starts at a tuft and uses the indices from the start of `tuft_indices`. The
    // device transforms the world-space vertices to screen pixels.
    // `screen_scale_draw_prescaled_indexed_primitive` (screen_scale.c) draws them past the
    // `DrawIndexedPrimitive` hook of the screen scale. That hook scales only screen-space vertices
    // and would leave these unchanged.
    int batch_vertex_limit = BATCH_TUFTS * TUFT_VERTICES;
    double call_seconds = 0;
    double slowest_seconds = 0;
    int call_count = 0;
    for (int slice_index = 0; slice_index < slice_count; slice_index++) {
        const GrassVertex *vertices = slices[slice_index].vertices;
        int vertex_count = slices[slice_index].vertex_count;
        for (int first_vertex_index = 0; first_vertex_index < vertex_count;
             first_vertex_index += batch_vertex_limit) {
            int batch_vertex_count = vertex_count - first_vertex_index;
            if (batch_vertex_count > batch_vertex_limit)
                batch_vertex_count = batch_vertex_limit;
            int batch_index_count = batch_vertex_count / TUFT_VERTICES * TUFT_INDICES;
            double call_start = profiler_now();
            screen_scale_draw_prescaled_indexed_primitive(
                device, D3DPT_TRIANGLELIST, GRASS_VERTEX_FORMAT,
                (void *)&vertices[first_vertex_index], (DWORD)batch_vertex_count, tuft_indices,
                (DWORD)batch_index_count, 0);
            double batch_seconds = profiler_now() - call_start;
            call_seconds += batch_seconds;
            slowest_seconds = batch_seconds > slowest_seconds ? batch_seconds : slowest_seconds;
            call_count++;
        }
    }

    // The slowest call counts as 1 call. With one solid and one edge pass per frame, the logged
    // slowest section then holds the slowest call of each frame.
    profiler_add_amount(call_section, call_seconds, call_count);
    profiler_add_amount(slowest_section, slowest_seconds, 1);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_TEXTUREFACTOR, saved_texture_factor);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_ALPHAREF, saved_alpha_reference);
    device->lpVtbl->SetRenderState(device, D3DRENDERSTATE_FOGCOLOR, saved_fog_color);
    if (is_trilinear) {
        device->lpVtbl->SetTextureStageState(device, 0, D3DTSS_MIPMAPLODBIAS, saved_mip_bias);
        restore_stage_states(device, TRILINEAR_STAGE_STATES, TRILINEAR_STAGE_STATE_COUNT,
                             saved_filter_states);
    }
    grass_restore_transform_states(device, &saved_transform_states);
    restore_game_states(device, render_states, render_state_count, saved_render_states,
                        saved_stage_states);
}


// `find_solid_alpha_reference` returns the alpha reference of the solid pass with soft edges. It
// runs from `ALPHA_REFERENCE` at an `edge_softness` of 0 to `SOFT_SOLID_ALPHA_REFERENCE` at 1. At
// 0, the solid pass draws the same pixels as without soft edges, and the edge pass draws nothing.
static DWORD find_solid_alpha_reference(float edge_softness) {
    float reference_range = SOFT_SOLID_ALPHA_REFERENCE - ALPHA_REFERENCE;
    return ALPHA_REFERENCE + (DWORD)lrintf(edge_softness * reference_range);
}


// `grass_draw_vertices` draws the solid pass. With soft edges, it draws only the nearly opaque
// pixels and leaves the others to `grass_draw_soft_edges`.
void grass_draw_vertices(IDirect3DDevice7 *device, void *texture, const GrassDrawStyle *style,
                         const GrassVertexSlice *slices, int slice_count) {
    DWORD alpha_reference = ALPHA_REFERENCE;
    if (style->is_soft_edged)
        alpha_reference = find_solid_alpha_reference(style->edge_softness);
    draw_grass_pass(device, texture, style, GRASS_RENDER_STATES, GRASS_RENDER_STATE_COUNT,
                    alpha_reference, MAX_ALPHA, slices, slice_count, PROFILE_GRASS_SOLID_CALLS,
                    PROFILE_GRASS_SOLID_SLOWEST_CALL);
}


// `grass_draw_soft_edges` blends the pixels that the solid pass of `grass_draw_vertices` dropped
// over the scene.
void grass_draw_soft_edges(IDirect3DDevice7 *device, void *texture, const GrassDrawStyle *style,
                           const GrassVertexSlice *slices, int slice_count) {
    // The edge alpha is scaled by the softness, and the alpha test compares it with the solid
    // pass alpha reference scaled by the same factor. The test then keeps the pixels that the
    // solid pass dropped, up to rounding.
    float edge_softness = style->edge_softness;
    DWORD solid_reference = find_solid_alpha_reference(edge_softness);
    DWORD edge_reference = (DWORD)lrintf((float)solid_reference * edge_softness);
    DWORD alpha_factor = (DWORD)lrintf(MAX_ALPHA * edge_softness);
    draw_grass_pass(device, texture, style, EDGE_RENDER_STATES, EDGE_RENDER_STATE_COUNT,
                    edge_reference, alpha_factor, slices, slice_count, PROFILE_GRASS_EDGE_CALLS,
                    PROFILE_GRASS_EDGE_SLOWEST_CALL);
}
