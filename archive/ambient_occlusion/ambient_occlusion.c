// STALE: the factor now scales the whole vertex light, capped at the full level of the color
// table, and no longer the ambient term alone.
// Ambient occlusion on the game models: the mod scales the ambient light of each mesh vertex by
// the share of the sky that the vertex sees. A worker thread bakes this share once per mesh and
// map, by casting rays from each vertex against the triangles of the same mesh. Other meshes and
// models add no occlusion. At draw time, a level ground plane under the model origin hides a
// further share, without regard to the terrain shape. Only the ambient term of the game's vertex
// light (0x4398c0) changes; the directional and point lights stay as they are.
//
// The mesh, surface, view and vertex light layouts are in docs/game/drawing.md ("Model surfaces",
// "Mesh arrays", "Vertex light", "Matrices"). Addresses are in gc.exe.

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#include "mod.h"
#include "game_object.h"

// Hooked functions and the ground height. Each stolen byte count covers whole instructions at the
// function start (TODO: confirm the instructions).
#define MESH_DRAW_ADDRESS 0x4476c0        // thiscall: mesh; view, distance
#define MESH_DRAW_STOLEN_BYTES 6
#define VERTEX_LIGHT_ADDRESS 0x4398c0     // thiscall: view; out color, position, normal
#define VERTEX_LIGHT_STOLEN_BYTES 6
#define GROUND_HEIGHT_ADDRESS 0x4e5e60    // cdecl: map x, map y in meters

// Mesh fields. Each array is a 0x14-byte object inside the mesh, with its count at `+4` and its
// data pointer at `+0xc`; the offsets below point at those two fields.
#define MESH_SURFACE_COUNT 0x8
#define MESH_SURFACES 0x10                // array of surface pointers
#define MESH_POSITION_COUNT 0x1c
#define MESH_POSITIONS 0x24               // 3 floats each: x, height, y
#define MESH_NORMAL_COUNT 0x30
#define MESH_NORMALS 0x38                 // 3 floats each
// Surface fields, with the polygon array in the same layout.
#define SURFACE_POLYGON_COUNT 0x10
#define SURFACE_POLYGONS 0x18
#define SURFACE_IS_SMOOTH 0x1c            // int: corners take their own normals when set
// Polygon entries of 8 bytes: corner list pointer, polygon normal index `u16`, corner count byte.
#define POLYGON_BYTES 8
#define POLYGON_CORNERS 0
#define POLYGON_NORMAL_INDEX 4
#define POLYGON_CORNER_COUNT 6
// Corner entries of 8 bytes: position index `u16`, normal index `u16`, and more.
#define CORNER_BYTES 8
#define CORNER_POSITION_INDEX 0
#define CORNER_NORMAL_INDEX 2
#define POSITION_BYTES 12

// View fields. The model matrix is a 4x4 float matrix for row vectors (x, height, y, 1), and its
// last row holds the model origin in the world.
#define VIEW_MODEL_MATRIX 0x4b4
#define MATRIX_SIDE 4
#define TRANSLATION_ROW 3
#define HEIGHT_AXIS 1
#define MAP_X_AXIS 0
#define MAP_Y_AXIS 2

// The vertex cache of the surface draw holds one record per mesh position, in position order.
#define VERTEX_CACHE_ADDRESS 0x6b08e0     // data address
#define VERTEX_RECORD_BYTES 0x6c

// WHY: the surface draw turns each lit color through the table at `[0x6ade00]`; the world
// table (settings `+0x5c0`) reaches 255 from index 96 on (docs/game/drawing.md, "Color").
#define COLOR_TABLE_POINTER_ADDRESS 0x6ade00
#define SETTINGS_POINTER_ADDRESS 0x6a8094
#define SETTINGS_WORLD_COLOR_TABLE 0x5c0
#define WORLD_TABLE_FULL_INDEX 96
#define COLOR_LEVEL_COUNT 255.0f

#define AXIS_COUNT 3
#define TRIANGLE_CORNERS 3
#define COLOR_CHANNEL_COUNT 3
// The ray count, the ray reach and the cosine pattern match an offline prototype that was used to
// tune them.
#define RAY_COUNT 48                      // rays per vertex
#define GOLDEN_ANGLE 2.39996323f          // radians, pi * (3 - sqrt(5))
#define RAY_DISTANCE_SHARE 0.5f           // ray reach, as a share of the mesh radius
#define RAY_START_SHARE 1e-3f             // ray start above the vertex, as a share of the radius
#define MIN_DETERMINANT 1e-12f            // smaller: the ray counts as parallel to the triangle
#define MIN_NORMAL_LENGTH 1e-6f           // shorter: the vertex has no usable normal
#define MAX_REFERENCE_ALIGNMENT 0.9f      // largest normal x size crossed with the x axis
// The mesh table has 16384 entries, more than the 9966 meshes of the whole game.
#define MESH_TABLE_BITS 14
#define MESH_TABLE_SIZE (1 << MESH_TABLE_BITS)
#define POINTER_HASH_FACTOR 2654435761u   // 2^32 divided by the golden ratio (Fibonacci hashing)
#define POINTER_ALIGNMENT_BITS 4          // mesh addresses are 16-byte aligned (TODO: confirm)
#define MAX_MESH_POSITIONS 65536          // the corners hold `u16` position indexes
#define PERCENT 100.0f

typedef float (*GroundHeightFunction)(float x, float y);
typedef int(THISCALL *DrawMeshFunction)(void *mesh, void *view, float distance);
typedef void(THISCALL *LightVertexFunction)(void *view, float *color, const float *position,
                                            const float *normal);

typedef float Vector3[AXIS_COUNT];

// The bake of a mesh is pending from its queuing until the bake thread publishes it. A mesh is
// skipped when its geometry cannot be copied or has no triangles. A skipped mesh draws without
// occlusion, and so does one whose bake fails on the thread, which stays pending.
typedef enum {
    BAKE_PENDING,
    BAKE_DONE,
    BAKE_SKIPPED,
} BakeState;

// One mesh table entry. The positions pointer and count tell a mesh from a later one at the same
// address. `job_id` holds the id of the last job queued for the entry, and `publish_bake` drops
// the result of an older job.
typedef struct {
    const void *mesh;
    const void *positions;
    int position_count;
    BakeState state;
    uint32_t job_id;
    float radius;                         // largest distance from the mean position, in mesh units
    float *open_shares;                    // open ray share of each position, from 0 to 1
} MeshOcclusion;

// A queued bake with its own copy of the mesh geometry, in one block: the struct, the positions,
// the summed corner normals of each position, then the triangles as position index triples.
typedef struct BakeJob {
    struct BakeJob *next;
    uint32_t id;
    int entry_index;
    int position_count;
    int triangle_count;
    Vector3 *positions;
    Vector3 *normals;
    uint16_t (*triangles)[TRIANGLE_CORNERS];
} BakeJob;

// A triangle as the ray test reads it, with a bounding sphere around its corners.
typedef struct {
    Vector3 corner;
    Vector3 first_edge;
    Vector3 second_edge;
    Vector3 center;
    float bounding_radius;
} BakeTriangle;

// A ray direction as its components along the tangent, the normal and the bitangent of a vertex.
typedef struct {
    float tangent;
    float normal;
    float bitangent;
} RayDirection;

// The baked mesh of the current mesh draw, and the values that turn a mesh position and normal
// into a ground plane share. `open_shares` is NULL outside a draw of a baked mesh.
typedef struct {
    const float *open_shares;
    const uint8_t *positions;
    int position_count;
    Vector3 height_column;                // model matrix column that gives the world height
    float height_offset;                  // model origin height above the ground under it
    float up_scale;                       // 1 / model scale
    float ground_fade_height;             // height above the ground where its share reaches 0
    float strength;                       // share of the occlusion applied, from 0 to 1
} DrawnMesh;

static const ModConfig *occlusion_config;
static DrawMeshFunction original_draw_mesh;
static LightVertexFunction original_light_vertex;
static bool is_mission_frame;
static DrawnMesh drawn_mesh;
static RayDirection ray_pattern[RAY_COUNT];

// The game thread and the bake thread share the mesh table, the job queue and the counts below
// under `bake_lock`. The mesh table is an open-addressing hash table keyed by the mesh address.
static MeshOcclusion mesh_table[MESH_TABLE_SIZE];
static CRITICAL_SECTION bake_lock;
static bool is_bake_lock_ready;
static HANDLE bake_event;
static HANDLE bake_thread;
static volatile bool is_bake_stopping;
static BakeJob *first_job;
static BakeJob *last_job;
static uint32_t last_job_id;
static int pending_job_count;
static int baked_mesh_count;
static int skipped_mesh_count;
static int logged_mesh_count;
static double bake_seconds;


// `find_dot_product` returns the dot product of two 3D vectors.
static float find_dot_product(const float *first, const float *second) {
    return first[0] * second[0] + first[1] * second[1] + first[2] * second[2];
}


// `subtract` writes `first` minus `second` to `difference`.
static void subtract(const float *first, const float *second, float *difference) {
    for (int axis = 0; axis < AXIS_COUNT; axis++)
        difference[axis] = first[axis] - second[axis];
}


// `find_cross_product` writes the cross product `first` x `second` to `product`.
static void find_cross_product(const float *first, const float *second, float *product) {
    product[0] = first[1] * second[2] - first[2] * second[1];
    product[1] = first[2] * second[0] - first[0] * second[2];
    product[2] = first[0] * second[1] - first[1] * second[0];
}


// `clamp_unit` limits `value` to the range from 0 to 1.
static float clamp_unit(float value) {
    if (value < 0)
        return 0;
    if (value > 1)
        return 1;
    return value;
}


// `read_seconds` returns the performance counter time in seconds, for the bake time in the log.
static double read_seconds(void) {
    LARGE_INTEGER frequency;
    LARGE_INTEGER count;
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&count);
    return (double)count.QuadPart / (double)frequency.QuadPart;
}


// `fill_ray_pattern` spreads the ray directions over the hemisphere around a normal, with a
// density in proportion to the cosine of their angle to it. Each ray takes an equal area of the
// unit disk, on a golden-angle spiral, and is lifted onto the hemisphere above that point.
static void fill_ray_pattern(void) {
    for (int ray_index = 0; ray_index < RAY_COUNT; ray_index++) {
        float radial = sqrtf((ray_index + 0.5f) / RAY_COUNT);        // sine of the normal angle
        float angle = ray_index * GOLDEN_ANGLE;                       // angle about the normal
        ray_pattern[ray_index] = (RayDirection){
            .tangent = radial * cosf(angle),
            .normal = sqrtf(1 - radial * radial),
            .bitangent = radial * sinf(angle),
        };
    }
}


// `find_mesh_radius` returns the largest distance from the mean position of the job mesh to any
// of its positions. The ray reach and the ray start offset scale with it.
static float find_mesh_radius(const BakeJob *job) {
    Vector3 center = {0};
    for (int position_index = 0; position_index < job->position_count; position_index++) {
        for (int axis = 0; axis < AXIS_COUNT; axis++)
            center[axis] += job->positions[position_index][axis] / job->position_count;
    }

    // Farthest position from the mean.
    float radius_squared = 0;
    for (int position_index = 0; position_index < job->position_count; position_index++) {
        Vector3 offset;
        subtract(job->positions[position_index], center, offset);
        float distance_squared = find_dot_product(offset, offset);
        if (distance_squared > radius_squared)
            radius_squared = distance_squared;
    }
    return sqrtf(radius_squared);
}


// `prepare_triangle` fills `triangle` from the job triangle at `triangle_index`: its first corner
// and the two edges from that corner, for the ray test, and a sphere around its corners.
static void prepare_triangle(const BakeJob *job, int triangle_index, BakeTriangle *triangle) {
    const uint16_t *corners = job->triangles[triangle_index];
    const float *first = job->positions[corners[0]];
    const float *second = job->positions[corners[1]];
    const float *third = job->positions[corners[2]];
    memcpy(triangle->corner, first, sizeof triangle->corner);
    subtract(second, first, triangle->first_edge);
    subtract(third, first, triangle->second_edge);

    // Without the sphere, each vertex would test its rays against every triangle of the mesh,
    // including those out of ray reach.
    for (int axis = 0; axis < AXIS_COUNT; axis++)
        triangle->center[axis] = (first[axis] + second[axis] + third[axis]) / TRIANGLE_CORNERS;
    float radius_squared = 0;
    for (int corner_index = 0; corner_index < TRIANGLE_CORNERS; corner_index++) {
        Vector3 offset;
        subtract(job->positions[corners[corner_index]], triangle->center, offset);
        float distance_squared = find_dot_product(offset, offset);
        if (distance_squared > radius_squared)
            radius_squared = distance_squared;
    }
    triangle->bounding_radius = sqrtf(radius_squared);
}


// `does_ray_hit` tells whether the ray from `origin` along the unit vector `direction` hits
// either side of `triangle` within `max_distance`. It uses the Moller-Trumbore test, which
// solves for the hit point as edge weights from the first corner, and for the ray distance.
static bool does_ray_hit(const float *origin, const float *direction,
                         const BakeTriangle *triangle, float max_distance) {
    Vector3 direction_cross_edge;
    find_cross_product(direction, triangle->second_edge, direction_cross_edge);
    float determinant = find_dot_product(triangle->first_edge, direction_cross_edge);
    if (fabsf(determinant) < MIN_DETERMINANT)
        return false;
    float inverse_determinant = 1 / determinant;

    // The hit point lies inside the triangle when both edge weights and their sum are in 0 to 1.
    Vector3 corner_offset;
    subtract(origin, triangle->corner, corner_offset);
    float first_weight =
        find_dot_product(corner_offset, direction_cross_edge) * inverse_determinant;
    if (first_weight < 0 || first_weight > 1)
        return false;
    Vector3 offset_cross_edge;
    find_cross_product(corner_offset, triangle->first_edge, offset_cross_edge);
    float second_weight = find_dot_product(direction, offset_cross_edge) * inverse_determinant;
    if (second_weight < 0 || first_weight + second_weight > 1)
        return false;
    float distance =
        find_dot_product(triangle->second_edge, offset_cross_edge) * inverse_determinant;
    return distance > 0 && distance < max_distance;
}


// `find_near_triangles` writes to `near_indexes` the indexes of the triangles whose bounding
// sphere comes closer to `origin` than `max_distance`, and returns their count. Only these
// triangles can block a ray from `origin` within that reach.
static int find_near_triangles(const float *origin, const BakeTriangle *triangles,
                               int triangle_count, float max_distance, int *near_indexes) {
    int near_count = 0;
    for (int triangle_index = 0; triangle_index < triangle_count; triangle_index++) {
        const BakeTriangle *triangle = &triangles[triangle_index];
        Vector3 offset;
        subtract(triangle->center, origin, offset);
        float reach = max_distance + triangle->bounding_radius;
        if (find_dot_product(offset, offset) < reach * reach)
            near_indexes[near_count++] = triangle_index;
    }
    return near_count;
}


// `find_tangents` writes two unit vectors that form, with the unit vector `normal`, a right-angled
// frame for the ray pattern.
static void find_tangents(const float *normal, float *tangent, float *bitangent) {
    // A cross product with a reference axis that is close to the normal would be short and
    // lose precision.
    Vector3 reference = {1, 0, 0};
    if (fabsf(normal[0]) > MAX_REFERENCE_ALIGNMENT) {
        reference[0] = 0;
        reference[2] = 1;
    }
    find_cross_product(normal, reference, tangent);
    float length = sqrtf(find_dot_product(tangent, tangent));
    for (int axis = 0; axis < AXIS_COUNT; axis++)
        tangent[axis] /= length;
    find_cross_product(normal, tangent, bitangent);
}


// `measure_open_share` returns the share of the pattern rays from a job position that hit no
// triangle within the ray reach. The pattern density makes this share the cosine-weighted share
// of the sky. `near_indexes` is scratch space with room for all triangle indexes.
static float measure_open_share(const BakeJob *job, int position_index,
                                const BakeTriangle *triangles, int *near_indexes, float radius) {
    // A position without a usable normal counts as fully open.
    Vector3 normal;
    memcpy(normal, job->normals[position_index], sizeof normal);
    float normal_length = sqrtf(find_dot_product(normal, normal));
    if (normal_length < MIN_NORMAL_LENGTH)
        return 1;
    for (int axis = 0; axis < AXIS_COUNT; axis++)
        normal[axis] /= normal_length;

    // The rays start a little above the vertex. Rays that start on the surface itself could hit
    // the triangles around the vertex.
    float max_distance = RAY_DISTANCE_SHARE * radius;
    Vector3 origin;
    for (int axis = 0; axis < AXIS_COUNT; axis++)
        origin[axis] =
            job->positions[position_index][axis] + normal[axis] * radius * RAY_START_SHARE;
    int near_count = find_near_triangles(origin, triangles, job->triangle_count, max_distance,
                                         near_indexes);

    // Count the rays that no near triangle blocks.
    Vector3 tangent;
    Vector3 bitangent;
    find_tangents(normal, tangent, bitangent);
    int open_count = 0;
    for (int ray_index = 0; ray_index < RAY_COUNT; ray_index++) {
        const RayDirection *ray = &ray_pattern[ray_index];
        Vector3 direction;
        for (int axis = 0; axis < AXIS_COUNT; axis++)
            direction[axis] = ray->tangent * tangent[axis] + ray->normal * normal[axis] +
                              ray->bitangent * bitangent[axis];
        bool is_blocked = false;
        for (int near_index = 0; near_index < near_count && !is_blocked; near_index++) {
            const BakeTriangle *triangle = &triangles[near_indexes[near_index]];
            is_blocked = does_ray_hit(origin, direction, triangle, max_distance);
        }
        if (!is_blocked)
            open_count++;
    }
    return (float)open_count / RAY_COUNT;
}


// `bake_open_shares` returns a new array with the open share of each job position, and writes the
// mesh radius to `radius`. It returns NULL when memory runs out or the bake thread stops.
static float *bake_open_shares(const BakeJob *job, float *radius) {
    *radius = find_mesh_radius(job);
    float *open_shares = malloc(job->position_count * sizeof *open_shares);
    BakeTriangle *triangles = malloc(job->triangle_count * sizeof *triangles);
    int *near_indexes = malloc(job->triangle_count * sizeof *near_indexes);
    bool is_done = open_shares && triangles && near_indexes;
    if (is_done) {
        for (int triangle_index = 0; triangle_index < job->triangle_count; triangle_index++)
            prepare_triangle(job, triangle_index, &triangles[triangle_index]);

        // Each position checks every mesh triangle, without a spatial index. The largest mesh of
        // the game has 1220 positions and 2432 triangles, and this was judged fast enough.
        for (int position_index = 0; position_index < job->position_count; position_index++) {
            // A core unload waits for this thread. Without this check, it could wait a few
            // tenths of a second for the bake of a large mesh.
            if (is_bake_stopping) {
                is_done = false;
                break;
            }
            open_shares[position_index] = measure_open_share(job, position_index, triangles,
                                                            near_indexes, *radius);
        }
    }
    free(triangles);
    free(near_indexes);
    if (!is_done) {
        free(open_shares);
        return NULL;
    }
    return open_shares;
}


// `take_next_job` removes the first job from the bake queue and returns it, or NULL when the
// queue is empty.
static BakeJob *take_next_job(void) {
    EnterCriticalSection(&bake_lock);
    BakeJob *job = first_job;
    if (job) {
        first_job = job->next;
        if (!first_job)
            last_job = NULL;
    }
    LeaveCriticalSection(&bake_lock);
    return job;
}


// `publish_bake` stores the bake result of `job` in its mesh table entry, and takes ownership of
// `open_shares`. It frees the result when the bake failed, or when the entry was reset or reused
// for another mesh after the job was queued. `seconds` is the bake time, for the log.
static void publish_bake(const BakeJob *job, float *open_shares, float radius, double seconds) {
    EnterCriticalSection(&bake_lock);
    pending_job_count--;
    bake_seconds += seconds;
    MeshOcclusion *entry = &mesh_table[job->entry_index];
    bool is_current = entry->state == BAKE_PENDING && entry->job_id == job->id;
    if (is_current && open_shares) {
        entry->open_shares = open_shares;
        entry->radius = radius;
        entry->state = BAKE_DONE;
        baked_mesh_count++;
        open_shares = NULL;
    }
    LeaveCriticalSection(&bake_lock);
    free(open_shares);
}


// `run_bake_thread` bakes the queued jobs one after the other, and waits for `bake_event` while
// the queue is empty, until `stop_ambient_occlusion` stops it. One thread was judged fast enough
// for the mesh sizes of the game.
static DWORD WINAPI run_bake_thread(void *unused) {
    (void)unused;
    fill_ray_pattern();
    while (!is_bake_stopping) {
        BakeJob *job = take_next_job();
        if (!job) {
            WaitForSingleObject(bake_event, INFINITE);
            continue;
        }
        double start_seconds = read_seconds();
        float radius = 0;
        float *open_shares = bake_open_shares(job, &radius);
        publish_bake(job, open_shares, radius, read_seconds() - start_seconds);
        free(job);
    }
    return 0;
}


// `count_surface_triangles` returns the number of triangles in the polygons of a game surface,
// when each polygon is split into a fan of triangles from its first corner.
static int count_surface_triangles(const void *surface) {
    int polygon_count = read_int(surface, SURFACE_POLYGON_COUNT);
    const uint8_t *polygons = read_pointer(surface, SURFACE_POLYGONS);
    if (!polygons)
        return 0;
    int triangle_count = 0;
    for (int polygon_index = 0; polygon_index < polygon_count; polygon_index++) {
        int corner_count =
            read_byte(&polygons[polygon_index * POLYGON_BYTES], POLYGON_CORNER_COUNT);
        if (corner_count >= TRIANGLE_CORNERS)
            triangle_count += corner_count - 2;
    }
    return triangle_count;
}


// `copy_surface_corners` adds the triangles of a game surface to `job`, after the
// `triangle_count` triangles already there, and adds the corner normals to the job normals. It
// returns false when a polygon has no corner list or a corner index is out of range.
static bool copy_surface_corners(const void *surface, BakeJob *job, const uint8_t *normals,
                                 int normal_count, int *triangle_count) {
    bool is_smooth = read_int(surface, SURFACE_IS_SMOOTH) != 0;
    int polygon_count = read_int(surface, SURFACE_POLYGON_COUNT);
    const uint8_t *polygons = read_pointer(surface, SURFACE_POLYGONS);
    if (!polygons)
        return true;
    for (int polygon_index = 0; polygon_index < polygon_count; polygon_index++) {
        const uint8_t *polygon = &polygons[polygon_index * POLYGON_BYTES];
        const uint8_t *corners = read_pointer(polygon, POLYGON_CORNERS);
        int corner_count = read_byte(polygon, POLYGON_CORNER_COUNT);
        int polygon_normal_index = read_u16(polygon, POLYGON_NORMAL_INDEX);
        if (!corners && corner_count > 0)
            return false;

        // A position sums the normals that the game lights its corners with: the corner normals
        // on a smooth surface, the polygon normal on a flat one. The rays of the bake spread
        // around the direction of that sum. Corners from the third on close a fan triangle.
        for (int corner_index = 0; corner_index < corner_count; corner_index++) {
            const uint8_t *corner = &corners[corner_index * CORNER_BYTES];
            int position_index = read_u16(corner, CORNER_POSITION_INDEX);
            int normal_index = polygon_normal_index;
            if (is_smooth)
                normal_index = read_u16(corner, CORNER_NORMAL_INDEX);
            if (position_index >= job->position_count || normal_index >= normal_count)
                return false;
            for (int axis = 0; axis < AXIS_COUNT; axis++)
                job->normals[position_index][axis] +=
                    read_float(normals, (normal_index * AXIS_COUNT + axis) * sizeof(float));
            if (corner_index < 2)
                continue;
            uint16_t *triangle = job->triangles[(*triangle_count)++];
            triangle[0] = read_u16(corners, CORNER_POSITION_INDEX);
            triangle[1] = read_u16(&corners[(corner_index - 1) * CORNER_BYTES],
                                   CORNER_POSITION_INDEX);
            triangle[2] = (uint16_t)position_index;
        }
    }
    return true;
}


// `make_bake_job` returns a new bake job with a copy of the positions, the summed normals and the
// triangles of a game mesh. It returns NULL for a mesh with no triangles or an invalid layout,
// and when memory runs out. The caller fills the job id, entry index and queue link.
static BakeJob *make_bake_job(const void *mesh) {
    int position_count = read_int(mesh, MESH_POSITION_COUNT);
    int normal_count = read_int(mesh, MESH_NORMAL_COUNT);
    int surface_count = read_int(mesh, MESH_SURFACE_COUNT);
    const uint8_t *positions = read_pointer(mesh, MESH_POSITIONS);
    const uint8_t *normals = read_pointer(mesh, MESH_NORMALS);
    void *const *surfaces = read_pointer(mesh, MESH_SURFACES);
    bool is_size_valid = position_count > 0 && position_count <= MAX_MESH_POSITIONS &&
                         normal_count > 0 && surface_count > 0;
    if (!is_size_valid || !positions || !normals || !surfaces)
        return NULL;
    int triangle_count = 0;
    for (int surface_index = 0; surface_index < surface_count; surface_index++)
        triangle_count += count_surface_triangles(surfaces[surface_index]);
    if (triangle_count == 0)
        return NULL;

    // The job holds a copy of the geometry. The game could free the mesh while the bake thread
    // reads it.
    size_t vector_bytes = (size_t)position_count * sizeof(Vector3);
    size_t triangle_bytes = (size_t)triangle_count * TRIANGLE_CORNERS * sizeof(uint16_t);
    BakeJob *job = malloc(sizeof *job + 2 * vector_bytes + triangle_bytes);
    if (!job)
        return NULL;
    job->position_count = position_count;
    job->triangle_count = triangle_count;
    job->positions = (Vector3 *)&job[1];
    job->normals = &job->positions[position_count];
    job->triangles = (void *)&job->normals[position_count];
    memcpy(job->positions, positions, vector_bytes);
    memset(job->normals, 0, vector_bytes);
    int copied_count = 0;
    for (int surface_index = 0; surface_index < surface_count; surface_index++) {
        if (!copy_surface_corners(surfaces[surface_index], job, normals, normal_count,
                                  &copied_count)) {
            free(job);
            return NULL;
        }
    }
    return job;
}


// `start_bake_thread` creates the queue event and the bake thread. The thread runs below normal
// priority; otherwise, the bakes could slow down the game frames. A failed start is only logged,
// and the queued meshes then stay without occlusion.
static void start_bake_thread(void) {
    bake_event = CreateEventA(NULL, FALSE, FALSE, NULL);
    bake_thread = CreateThread(NULL, 0, run_bake_thread, NULL, 0, NULL);
    if (bake_thread)
        SetThreadPriority(bake_thread, THREAD_PRIORITY_BELOW_NORMAL);
    else
        write_log("ambient occlusion: the bake thread did not start");
}


// `queue_mesh_bake` copies the mesh of a table entry into a new job at the end of the bake queue,
// and wakes the bake thread, which it starts at the first job. It marks the entry as skipped
// when the job cannot be made, or once the thread has stopped. The caller holds `bake_lock`.
static void queue_mesh_bake(int entry_index) {
    MeshOcclusion *entry = &mesh_table[entry_index];
    BakeJob *job = NULL;
    if (!is_bake_stopping)
        job = make_bake_job(entry->mesh);
    if (!job) {
        entry->state = BAKE_SKIPPED;
        skipped_mesh_count++;
        return;
    }
    if (!bake_event)
        start_bake_thread();

    // Append the job.
    job->id = ++last_job_id;
    job->entry_index = entry_index;
    job->next = NULL;
    entry->job_id = job->id;
    entry->state = BAKE_PENDING;
    if (last_job)
        last_job->next = job;
    else
        first_job = job;
    last_job = job;
    pending_job_count++;
    SetEvent(bake_event);
}


// `find_entry_index` returns the mesh table index of `mesh`, or of the free entry where it would
// go, by linear probing from its hash. It returns -1 when the table is full. The caller holds
// `bake_lock`.
static int find_entry_index(const void *mesh) {
    // The hash keeps its top `MESH_TABLE_BITS` bits, which Fibonacci hashing mixes best.
    uint32_t hash = (uint32_t)((uintptr_t)mesh >> POINTER_ALIGNMENT_BITS) * POINTER_HASH_FACTOR;
    uint32_t first_index = hash >> (32 - MESH_TABLE_BITS);
    for (int probe_index = 0; probe_index < MESH_TABLE_SIZE; probe_index++) {
        int entry_index = (int)((first_index + probe_index) & (MESH_TABLE_SIZE - 1));
        const void *entry_mesh = mesh_table[entry_index].mesh;
        if (entry_mesh == mesh || !entry_mesh)
            return entry_index;
    }
    return -1;
}


// `find_baked_mesh` returns the mesh table entry of a game mesh once its bake is done, or NULL.
// It queues the bake of a mesh that the table does not know yet. The bake thread does not change
// an entry once it is done, and the caller reads it without the lock.
static const MeshOcclusion *find_baked_mesh(const void *mesh) {
    const void *positions = read_pointer(mesh, MESH_POSITIONS);
    int position_count = read_int(mesh, MESH_POSITION_COUNT);
    EnterCriticalSection(&bake_lock);
    int entry_index = find_entry_index(mesh);
    MeshOcclusion *entry = entry_index >= 0 ? &mesh_table[entry_index] : NULL;

    // The game could free a mesh and build another one at the same address, with other
    // positions. Without the position check, the new mesh would take the old bake.
    bool is_known = entry && entry->mesh == mesh && entry->positions == positions &&
                    entry->position_count == position_count;
    if (entry && !is_known) {
        free(entry->open_shares);
        *entry = (MeshOcclusion){
            .mesh = mesh,
            .positions = positions,
            .position_count = position_count,
        };
        queue_mesh_bake(entry_index);
    }
    bool is_ready = entry && entry->state == BAKE_DONE;
    LeaveCriticalSection(&bake_lock);
    return is_ready ? entry : NULL;
}


// `prepare_drawn_mesh` fills `drawn_mesh` for the draw of a baked mesh with the view of the
// draw. It leaves `drawn_mesh` empty for a mesh whose bake is not done, or a flat model matrix.
static void prepare_drawn_mesh(const void *mesh, const void *view) {
    const MeshOcclusion *entry = find_baked_mesh(mesh);
    if (!entry || entry->radius <= 0)
        return;

    // The model matrix takes row vectors. Its height column turns a mesh position into a world
    // height, and its length is the model scale (for a turn and an even scale). Its translation
    // row holds the model origin in the world.
    const float *matrix = get_field_address(view, VIEW_MODEL_MATRIX);
    Vector3 height_column;
    for (int axis = 0; axis < AXIS_COUNT; axis++)
        height_column[axis] = matrix[axis * MATRIX_SIDE + HEIGHT_AXIS];
    float scale = sqrtf(find_dot_product(height_column, height_column));
    if (scale <= 0)
        return;
    const float *origin = &matrix[TRANSLATION_ROW * MATRIX_SIDE];

    // The ground plane is level, at the ground height under the model origin; the terrain shape
    // around the model is ignored. Its share fades out at the ray reach of the bake.
    GroundHeightFunction get_ground_height = (GroundHeightFunction)GROUND_HEIGHT_ADDRESS;
    float ground_height = get_ground_height(origin[MAP_X_AXIS], origin[MAP_Y_AXIS]);
    drawn_mesh = (DrawnMesh){
        .open_shares = entry->open_shares,
        .positions = entry->positions,
        .position_count = entry->position_count,
        .height_offset = origin[HEIGHT_AXIS] - ground_height,
        .up_scale = 1 / scale,
        .ground_fade_height = RAY_DISTANCE_SHARE * entry->radius * scale,
        .strength = occlusion_config->ambient_occlusion_percent / PERCENT,
    };
    memcpy(drawn_mesh.height_column, height_column, sizeof height_column);
}


// STALE: outside a mesh draw, the vertex light keeps the game color.
// `hook_draw_mesh` runs in place of the mesh draw (0x4476c0), and gives `light_vertex` the baked
// mesh during the draw, while the setting is on in a mission frame. Outside a mesh draw, the
// vertex light keeps the game ambient color.
static int THISCALL hook_draw_mesh(void *mesh, void *view, float distance) {
    if (is_mission_frame && occlusion_config->is_ambient_occlusion_on)
        prepare_drawn_mesh(mesh, view);
    int result = original_draw_mesh(mesh, view, distance);
    drawn_mesh.open_shares = NULL;
    return result;
}


static bool find_cache_position_index(const uint8_t *record, int *position_index) {
    if ((uintptr_t)record < VERTEX_CACHE_ADDRESS)
        return false;
    uintptr_t record_offset = (uintptr_t)record - VERTEX_CACHE_ADDRESS;
    if (record_offset % VERTEX_RECORD_BYTES)
        return false;
    uintptr_t record_index = record_offset / VERTEX_RECORD_BYTES;
    if (record_index >= (uintptr_t)drawn_mesh.position_count)
        return false;
    *position_index = (int)record_index;
    return true;
}


// STALE: the factor now scales the whole vertex light, as `find_light_factor`.
// `find_ambient_factor` returns the factor for the ambient color of the vertex at the vertex cache
// `record`, from 0 to 1, with the mesh `normal`. It returns 1 outside a draw of a baked mesh, and
// for a record that does not map to a mesh position.
static float find_light_factor(const uint8_t *record, const float *normal) {
    int position_index = 0;
    if (!drawn_mesh.open_shares || !find_cache_position_index(record, &position_index))
        return 1;

    // A level plane through the vertex hides (1 - `up`) / 2 of the cosine-weighted sky, where
    // `up` is the height part of the unit normal: none for a surface that faces up, half for one
    // that faces sideways, and all of it for one that faces down. The share falls to 0 as the
    // vertex rises to `ground_fade_height` above the ground. The bake and the ground count as
    // independent, and their open shares multiply.
    Vector3 position;
    memcpy(position, &drawn_mesh.positions[position_index * POSITION_BYTES], sizeof position);
    float height = find_dot_product(position, drawn_mesh.height_column) + drawn_mesh.height_offset;
    float up = find_dot_product(normal, drawn_mesh.height_column) * drawn_mesh.up_scale;
    float closeness = clamp_unit(1 - height / drawn_mesh.ground_fade_height);
    float ground_share = (1 - up) / 2 * closeness;
    float open_share = drawn_mesh.open_shares[position_index] * (1 - ground_share);
    // The strength setting moves the factor from 1 (at 0%) to the open share (at 100%).
    return 1 - drawn_mesh.strength * (1 - open_share);
}


static float find_full_light_level(void) {
    const uint8_t *settings = read_pointer((const void *)SETTINGS_POINTER_ADDRESS, 0);
    const uint8_t *table = read_pointer((const void *)COLOR_TABLE_POINTER_ADDRESS, 0);
    if (settings && table == &settings[SETTINGS_WORLD_COLOR_TABLE])
        return WORLD_TABLE_FULL_INDEX / COLOR_LEVEL_COUNT;
    return 1;
}


// STALE: the game light runs unchanged, and its color, capped at the full level of the color
// table, is scaled by the factor.
// `light_vertex` runs the game vertex light with the view ambient color scaled by the factor of
// the vertex at `record`, then puts the game color back. The other arguments are those of the
// vertex light. The view ambient color is the only input that changes.
static void light_vertex(void *view, const uint8_t *record, float *color, const float *position,
                         const float *normal) {
    original_light_vertex(view, color, position, normal);
    float factor = find_light_factor(record, normal);
    if (factor >= 1)
        return;

    // WHY: a lit face often goes past the full level of the table, and a smaller light there
    // would still show at full brightness.
    float full_light = find_full_light_level();
    for (int channel = 0; channel < COLOR_CHANNEL_COUNT; channel++)
        color[channel] = fminf(color[channel], full_light) * factor;
}


// `hook_light_vertex` runs in place of the vertex light (0x4398c0), and calls `light_vertex` with
// the view from `ecx`, the vertex cache record from `esi` and the three stack arguments. Both
// callers (0x44fcb0 and 0x44f710) keep the record of the lit position in `esi`.
__attribute__((naked)) static void hook_light_vertex(void) {
    // C code cannot read `esi`, and this stub has no C body. Each push moves `esp` by 4, and
    // `12(%esp)` then reaches the next lower argument: normal, position, then color. The stub
    // drops its 5 pushes after the cdecl call, and pops the 3 arguments as the thiscall
    // original does.
    __asm__ volatile("pushl 12(%%esp)\n\t"
                     "pushl 12(%%esp)\n\t"
                     "pushl 12(%%esp)\n\t"
                     "pushl %%esi\n\t"
                     "pushl %%ecx\n\t"
                     "call %P0\n\t"
                     "addl $20, %%esp\n\t"
                     "ret $12\n\t"
                     :
                     : "i"(light_vertex));
}


// `note_occlusion_frame` keeps whether this frame is a mission frame, for the mesh draw hook. Each
// time the bake queue runs empty after new bakes or skips, it logs the counts and the total bake
// time. It runs once per frame.
void note_occlusion_frame(bool is_mission) {
    is_mission_frame = is_mission;
    if (!is_bake_lock_ready)
        return;
    EnterCriticalSection(&bake_lock);
    bool is_idle = pending_job_count == 0;
    int baked_count = baked_mesh_count;
    int skipped_count = skipped_mesh_count;
    double seconds = bake_seconds;
    LeaveCriticalSection(&bake_lock);
    if (!is_idle || baked_count + skipped_count == logged_mesh_count)
        return;
    write_log("ambient occlusion: %d meshes baked, %d skipped, %.2f s of bake time", baked_count,
              skipped_count, seconds);
    logged_mesh_count = baked_count + skipped_count;
}


// `note_occlusion_map_loaded` frees all bakes and queued jobs at each map load, and the meshes
// of the new map are baked again as they are drawn. A bake still running on the thread finishes,
// and `publish_bake` drops its result.
void note_occlusion_map_loaded(void) {
    if (!is_bake_lock_ready)
        return;
    EnterCriticalSection(&bake_lock);
    for (int entry_index = 0; entry_index < MESH_TABLE_SIZE; entry_index++)
        free(mesh_table[entry_index].open_shares);
    memset(mesh_table, 0, sizeof mesh_table);
    while (first_job) {
        BakeJob *job = first_job;
        first_job = job->next;
        free(job);
        pending_job_count--;
    }
    last_job = NULL;
    LeaveCriticalSection(&bake_lock);
}


// `stop_ambient_occlusion` stops the bake thread and waits for it, before a core unload. After
// the stop, new meshes are skipped. The lock stays initialized: a mesh draw between this call
// and the unload could still enter it.
void stop_ambient_occlusion(void) {
    if (!bake_thread)
        return;
    is_bake_stopping = true;
    SetEvent(bake_event);
    WaitForSingleObject(bake_thread, INFINITE);
    CloseHandle(bake_thread);
    bake_thread = NULL;
}


// `install_ambient_occlusion_hooks` hooks the vertex light and the mesh draw, and keeps `config`
// for the ambient occlusion settings. The mesh draw hook is installed only after the vertex light
// hook; without it, the draw hook would have no effect. A failed hook is only logged.
void install_ambient_occlusion_hooks(InstallHookFunction install_hook, const ModConfig *config) {
    occlusion_config = config;
    InitializeCriticalSection(&bake_lock);
    is_bake_lock_ready = true;
    original_light_vertex = install_hook(VERTEX_LIGHT_ADDRESS, VERTEX_LIGHT_STOLEN_BYTES,
                                         (const void *)hook_light_vertex);
    if (!original_light_vertex) {
        write_log("hook of the vertex light failed: no ambient occlusion");
        return;
    }
    original_draw_mesh = install_hook(MESH_DRAW_ADDRESS, MESH_DRAW_STOLEN_BYTES,
                                      (const void *)hook_draw_mesh);
    if (!original_draw_mesh)
        write_log("hook of the mesh draw failed: no ambient occlusion");
}
