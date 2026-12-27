/*
 * The bridge between the frontend, which speaks Direct3D, and the backend, which speaks Metal.
 *
 * There is one function, iv_call. It takes the number of an operation and a pointer to that operation's parameters.
 * That is also the shape of a Wine unix call, so the same frontend can run in a Windows program later.
 *
 * Rules:
 *  - Only fixed-size numbers, handles and plain structs. Every struct has the same layout on Windows and macOS.
 *  - Memory is passed as a 64-bit address and a size. The receiver does not keep it after the call.
 *  - A handle is a number that only the backend understands. 0 means none.
 *  - Drawing is recorded by the frontend as a stream of iv_cmd_ structs and crosses the bridge once per submission.
 *  - Any thread may call. Two calls must not use one queue or one swap chain's Present in an order that matters
 *    without the caller's own lock.
 */
#ifndef IRONVEIL_BRIDGE_H
#define IRONVEIL_BRIDGE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t iv_object;
typedef uint64_t iv_address;

typedef int32_t iv_status;
enum {
    IV_OK = 0,
    IV_ERROR_FAILED = -1,
    IV_ERROR_INVALID = -2,       /* the parameters make no sense: a mistake of the program */
    IV_ERROR_UNSUPPORTED = -3,   /* valid, but the backend cannot do it yet */
    IV_ERROR_OUT_OF_MEMORY = -4,
    IV_ERROR_DEVICE_LOST = -5,   /* the GPU failed. Nothing works any more on this device */
    IV_ERROR_NOT_VISIBLE = -6    /* the window shows nothing now, so there was no picture to present to */
};

enum iv_function {
    IV_DEVICE_CREATE,
    IV_DEVICE_STATUS,
    IV_OBJECT_RELEASE,
    IV_QUEUE_CREATE,
    IV_QUEUE_SUBMIT,
    IV_QUEUE_SIGNAL,
    IV_QUEUE_WAIT,
    IV_BUFFER_CREATE,
    IV_TEXTURE_CREATE,
    IV_PIPELINE_CREATE,
    IV_FENCE_CREATE,
    IV_FENCE_VALUE,
    IV_FENCE_SIGNAL,
    IV_FENCE_WAIT,
    IV_SWAPCHAIN_CREATE,
    IV_SWAPCHAIN_PRESENT,
    IV_ROOT_SIGNATURE_LAYOUT,
    IV_TEXTURE_VIEW_CREATE,
    IV_SAMPLER_CREATE,
    IV_FUNCTION_COUNT
};

iv_status iv_call(uint32_t function, void *params);

/* ---- Objects ---- */

typedef struct {
    iv_object device;           /* out */
    uint64_t adapter_id;        /* out: the same number for the same GPU */
    uint64_t memory_size;       /* out: bytes a program should stay under */
    char name[64];              /* out: UTF-8 */
} iv_device_create_params;

typedef struct {
    iv_object device;
} iv_device_status_params;      /* the status is the result of the call */

typedef struct {
    iv_object object;           /* any kind of handle */
} iv_object_release_params;

typedef struct {
    iv_object device;
    iv_object queue;            /* out */
} iv_queue_create_params;

enum {
    IV_MEMORY_SHARED = 0,       /* the CPU and the GPU can use it */
    IV_MEMORY_GPU = 1           /* only the GPU, which can be faster */
};

typedef struct {
    iv_object device;
    uint64_t size;
    uint32_t memory;
    uint32_t reserved;
    iv_object buffer;           /* out */
    iv_address cpu_address;     /* out: valid until the buffer is released. 0 for GPU memory */
    uint64_t gpu_address;       /* out */
} iv_buffer_create_params;

enum { IV_TEXTURE_TARGET = 1, IV_TEXTURE_DEPTH = 2, IV_TEXTURE_SHADER = 4 }; /* what a texture is used for */

typedef struct {
    iv_object device;
    uint32_t width;
    uint32_t height;
    uint32_t format;            /* a DXGI_FORMAT number, here and everywhere below */
    uint32_t levels;            /* mip levels: the texture and its smaller copies */
    uint32_t usage;
    uint32_t reserved;
    iv_object texture;          /* out */
} iv_texture_create_params;

/* What a shader reads to find a buffer, texture or sampler. The frontend puts these into descriptor heaps. The layout is
 * that of IRDescriptorTableEntry in Apple's shader converter, which the backend checks when it is compiled. */
typedef struct {
    uint64_t address;           /* of a buffer, or the number of a sampler */
    uint64_t texture;           /* the number of a texture */
    uint64_t metadata;          /* the size of a buffer in bytes */
} iv_descriptor;

/* A view shows some levels of a texture to shaders. It lives as long as the texture. */
typedef struct {
    iv_object texture;
    uint32_t first_level;
    uint32_t levels;
    iv_descriptor descriptor;   /* out */
} iv_texture_view_create_params;

enum { IV_ADDRESS_WRAP = 1, IV_ADDRESS_MIRROR = 2, IV_ADDRESS_CLAMP = 3 }; /* the numbers of D3D12_TEXTURE_ADDRESS_MODE */

/* Samplers live as long as the device. Equal ones are shared. */
typedef struct {
    iv_object device;
    uint32_t linear_min, linear_mag, linear_mip;
    uint32_t anisotropy;        /* 1: none */
    uint32_t address_u, address_v, address_w;
    float min_lod, max_lod, lod_bias;
    iv_descriptor descriptor;   /* out */
} iv_sampler_create_params;

/* Where the arguments of each root parameter are in the block of memory that shaders read them from. A root signature with
 * static samplers has one more place at the end, for the address of a table with an iv_descriptor for each of them. */
enum { IV_MAX_ROOT_PARAMETERS = 65, IV_MAX_ROOT_SIZE = 512 };
typedef struct {
    iv_address blob;            /* a serialized root signature */
    uint64_t blob_size;
    uint32_t count;             /* out */
    uint32_t size;              /* out: of the whole block, in bytes */
    struct { uint32_t offset, size; } parameters[IV_MAX_ROOT_PARAMETERS]; /* out */
} iv_root_signature_layout_params;

enum { IV_CULL_NONE = 1, IV_CULL_FRONT = 2, IV_CULL_BACK = 3 }; /* the numbers of D3D12_CULL_MODE */

/* One value that a vertex shader reads from a vertex buffer. */
typedef struct {
    char name[60];              /* the semantic in lower case with its number, such as texcoord0 */
    uint32_t format;
    uint32_t slot;
    uint32_t offset;
} iv_input_element;

typedef struct {
    iv_object device;
    iv_address vertex_shader;   /* DXIL containers */
    uint64_t vertex_shader_size;
    iv_address pixel_shader;
    uint64_t pixel_shader_size;
    iv_address root_signature;  /* a serialized root signature */
    uint64_t root_signature_size;
    uint32_t target_format;
    uint32_t write_mask;        /* red 1, green 2, blue 4, alpha 8 */
    uint32_t cull_mode;
    uint32_t front_counter_clockwise;
    uint32_t depth_clip;
    uint32_t depth_format;      /* 0: no depth buffer */
    uint32_t depth_test;
    uint32_t depth_write;
    uint32_t depth_compare;     /* a D3D12_COMPARISON_FUNC number */
    uint32_t input_count;
    iv_address inputs;          /* iv_input_element[input_count] */
    iv_object pipeline;         /* out */
    char message[256];          /* out: why it failed */
} iv_pipeline_create_params;

/* ---- Fences: a number that only grows, which the CPU and the GPU can both set and wait for ---- */

typedef struct {
    iv_object device;
    uint64_t value;
    iv_object fence;            /* out */
} iv_fence_create_params;

typedef struct {
    iv_object fence;
    uint64_t value;             /* out */
} iv_fence_value_params;

typedef struct {
    iv_object fence;
    uint64_t value;
} iv_fence_signal_params, iv_fence_wait_params; /* a wait returns when the value is reached or the device is lost */

typedef struct {
    iv_object queue;
    iv_object fence;
    uint64_t value;
} iv_queue_signal_params, iv_queue_wait_params;

/* ---- Swap chains ---- */

enum { IV_MAX_BACK_BUFFERS = 16 };

typedef struct {
    iv_object queue;
    uint64_t window;            /* the program's HWND */
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t reserved;
    iv_object swapchain;        /* out */
} iv_swapchain_create_params;

/* Shows a texture in the window, scaled to fit. The texture can be used again right after the call. */
typedef struct {
    iv_object swapchain;
    iv_object texture;
    uint32_t wait_for_display;  /* 1: at most one picture per refresh of the display */
    uint32_t reserved;
} iv_swapchain_present_params;

/* ---- Recorded commands ---- */

typedef struct {
    iv_address commands;        /* iv_cmd_ structs, one after another */
    uint64_t size;
} iv_command_list;

typedef struct {
    iv_object queue;
    iv_address lists;           /* iv_command_list[count] */
    uint32_t count;
    uint32_t reserved;
} iv_queue_submit_params;

enum iv_command_type {
    IV_CMD_SET_TARGET = 1,
    IV_CMD_CLEAR_TARGET,
    IV_CMD_SET_PIPELINE,
    IV_CMD_SET_VIEWPORT,
    IV_CMD_SET_SCISSOR,
    IV_CMD_SET_TOPOLOGY,
    IV_CMD_DRAW,
    IV_CMD_COPY_TEXTURE_TO_BUFFER,
    IV_CMD_CLEAR_DEPTH,
    IV_CMD_SET_ROOT_ARGUMENTS,
    IV_CMD_SET_VERTEX_BUFFER,
    IV_CMD_SET_INDEX_BUFFER,
    IV_CMD_DRAW_INDEXED,
    IV_CMD_COPY_BUFFER,
    IV_CMD_COPY_BUFFER_TO_TEXTURE
};

/* Every command starts with this. The size is that of the whole struct, always a multiple of 8. */
typedef struct {
    uint32_t type;
    uint32_t size;
} iv_cmd_header;

typedef struct { iv_cmd_header header; iv_object texture; iv_object depth; } iv_cmd_set_target;  /* 0: none */
typedef struct { iv_cmd_header header; iv_object texture; float color[4]; } iv_cmd_clear_target;
typedef struct { iv_cmd_header header; iv_object pipeline; } iv_cmd_set_pipeline;
typedef struct { iv_cmd_header header; float x, y, width, height, min_depth, max_depth; } iv_cmd_set_viewport;
typedef struct { iv_cmd_header header; int32_t left, top, right, bottom; } iv_cmd_set_scissor;
typedef struct { iv_cmd_header header; uint32_t topology, reserved; } iv_cmd_set_topology; /* a D3D_PRIMITIVE_TOPOLOGY number */
typedef struct {
    iv_cmd_header header;
    uint32_t vertex_count, instance_count, first_vertex, first_instance;
} iv_cmd_draw;
typedef struct { iv_cmd_header header; iv_object texture; float depth; uint32_t reserved; } iv_cmd_clear_depth;
typedef struct {
    iv_cmd_header header;
    uint32_t size, reserved;
    uint8_t bytes[IV_MAX_ROOT_SIZE];
} iv_cmd_set_root_arguments;
typedef struct {
    iv_cmd_header header;
    iv_object buffer;           /* 0: none */
    uint64_t offset;
    uint32_t slot, stride;
} iv_cmd_set_vertex_buffer;
typedef struct {
    iv_cmd_header header;
    iv_object buffer;           /* 0: none */
    uint64_t offset;
    uint32_t size;              /* bytes of indices from the offset on */
    uint32_t index_size;        /* 2 or 4 */
} iv_cmd_set_index_buffer;
typedef struct {
    iv_cmd_header header;
    uint32_t index_count, instance_count, first_index;
    int32_t base_vertex;
    uint32_t first_instance, reserved;
} iv_cmd_draw_indexed;
typedef struct { iv_cmd_header header; iv_object to; uint64_t to_offset; iv_object from; uint64_t from_offset, size; } iv_cmd_copy_buffer;
/* For both directions between a texture and a buffer. */
typedef struct {
    iv_cmd_header header;
    iv_object texture;
    iv_object buffer;
    uint64_t buffer_offset;
    uint32_t row_pitch;         /* bytes from one row to the next in the buffer */
    uint32_t level;
    uint32_t x, y, width, height; /* in the texture */
} iv_cmd_copy_texture_to_buffer, iv_cmd_copy_buffer_to_texture;

#ifdef __cplusplus
}

/* A changed size means that Windows and macOS would read different things. */
static_assert(sizeof(iv_device_create_params) == 88 && sizeof(iv_buffer_create_params) == 48);
static_assert(sizeof(iv_texture_create_params) == 40 && sizeof(iv_pipeline_create_params) == 368);
static_assert(sizeof(iv_descriptor) == 24 && sizeof(iv_texture_view_create_params) == 40 && sizeof(iv_sampler_create_params) == 72);
static_assert(sizeof(iv_root_signature_layout_params) == 544 && sizeof(iv_input_element) == 72);
static_assert(sizeof(iv_cmd_set_root_arguments) == 528 && sizeof(iv_cmd_draw_indexed) == 32 && sizeof(iv_cmd_set_index_buffer) == 32);
static_assert(sizeof(iv_queue_signal_params) == 24 && sizeof(iv_swapchain_create_params) == 40);
static_assert(sizeof(iv_swapchain_present_params) == 24 && sizeof(iv_queue_submit_params) == 24);
static_assert(sizeof(iv_cmd_clear_target) == 32 && sizeof(iv_cmd_set_viewport) == 32 && sizeof(iv_cmd_draw) == 24);
static_assert(sizeof(iv_cmd_copy_texture_to_buffer) == 56);
#endif
#endif
