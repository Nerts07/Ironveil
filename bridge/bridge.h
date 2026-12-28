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
    IV_ERROR_NOT_VISIBLE = -6,   /* the window shows nothing now, so there was no picture to present to */
    IV_ERROR_OUTDATED = -7,      /* saved data comes from another version of this engine */
    IV_ERROR_LAST = IV_ERROR_OUTDATED  /* always the last one above. Anything beyond means that the backend crashed in Wine */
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
    IV_COMPUTE_PIPELINE_CREATE,
    IV_BUFFER_VIEW_CREATE,
    IV_QUERY_HEAP_CREATE,
    IV_DEVICE_CLOCK,
    IV_DEVICE_MEMORY,
    IV_HEAP_CREATE,
    IV_TEXTURE_SIZE,
    IV_SET_RESIDENT,
    IV_PIPELINE_SAVE,
    IV_FENCE_WATCH,
    IV_FENCE_NEXT,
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
    uint64_t time;              /* out: now, on the clock that time queries use */
    uint64_t frequency;         /* out: how far that clock goes in a second */
} iv_device_clock_params;

typedef struct {
    iv_object device;
    uint64_t budget;            /* out: bytes that this program should stay under */
    uint64_t usage;             /* out: bytes that are kept ready for the GPU now */
} iv_device_memory_params;

/* Buffers, textures, heaps and query heaps are kept ready for the GPU, so that nothing has to wait for them. Otherwise
 * the system may move them away when memory is short. Every new object has one request to be ready. This adds one to each
 * of the objects or takes one back. */
typedef struct {
    iv_object device;
    iv_address objects;         /* iv_object[count] */
    uint32_t count;
    uint32_t resident;          /* 1: add a request, 0: take one back */
} iv_set_resident_params;

typedef struct {
    iv_object device;
    iv_object queue;            /* out */
} iv_queue_create_params;

enum {
    IV_MEMORY_SHARED = 0,       /* the CPU and the GPU can use it */
    IV_MEMORY_GPU = 1           /* only the GPU, which can be faster */
};

/* A piece of memory in which the program places buffers and textures by itself. They may overlap. */
typedef struct {
    iv_object device;
    uint64_t size;
    uint32_t memory;
    uint32_t reserved;
    iv_object heap;             /* out */
} iv_heap_create_params;

typedef struct {
    iv_object device;
    iv_object heap;             /* 0: memory of its own. Otherwise the heap must live longer, and be of the same memory */
    uint64_t heap_offset;
    uint64_t size;
    uint32_t memory;
    uint32_t reserved;
    iv_object buffer;           /* out */
    iv_address cpu_address;     /* out: valid until the buffer is released. 0 for GPU memory */
    uint64_t gpu_address;       /* out */
} iv_buffer_create_params;

/* What kind of texture a shader sees. The first three with only one layer and sample are also how a texture is made. */
enum {
    IV_TEXTURE_1D = 1, IV_TEXTURE_1D_ARRAY = 2, IV_TEXTURE_2D = 3, IV_TEXTURE_2D_ARRAY = 4, IV_TEXTURE_2D_SAMPLES = 5, IV_TEXTURE_2D_SAMPLES_ARRAY = 6,
    IV_TEXTURE_3D = 7, IV_TEXTURE_CUBE = 8, IV_TEXTURE_CUBE_ARRAY = 9
};
enum { IV_TEXTURE_TARGET = 1, IV_TEXTURE_DEPTH = 2, IV_TEXTURE_SHADER = 4, IV_TEXTURE_WRITE = 8 }; /* what a texture is used for */

typedef struct {
    iv_object device;
    iv_object heap;             /* as for a buffer */
    uint64_t heap_offset;
    uint32_t kind;              /* IV_TEXTURE_1D, 2D or 3D. A cube is a 2D texture with 6 layers */
    uint32_t width;
    uint32_t height;
    uint32_t depth;             /* of a 3D texture, and 1 otherwise */
    uint32_t layers;            /* pictures of the same size, one after another. 1 for a 3D texture */
    uint32_t samples;           /* for each pixel. More than 1 only for 2D */
    uint32_t format;            /* a DXGI_FORMAT number, here and everywhere below. One without a type can have views of several */
    uint32_t levels;            /* mip levels: the texture and its smaller copies */
    uint32_t usage;
    uint32_t reserved;
    iv_object texture;          /* out */
} iv_texture_create_params;

/* What such a texture needs in a heap. */
typedef struct {
    iv_texture_create_params texture;
    uint64_t size;              /* out, in bytes */
    uint64_t alignment;         /* out: the offset must be a multiple of this */
} iv_texture_size_params;

/* What a shader reads to find a buffer, texture or sampler. The frontend puts these into descriptor heaps. The layout is
 * that of IRDescriptorTableEntry in Apple's shader converter, which the backend checks when it is compiled. */
typedef struct {
    uint64_t address;           /* of a buffer, or the number of a sampler */
    uint64_t texture;           /* the number of a texture */
    uint64_t metadata;          /* the size of a buffer in bytes */
} iv_descriptor;

/* A view of a part of a buffer that needs more than its address and size. With a format, the GPU converts each value.
 * With a counter, shaders can append items and take them away. It lives as long as both buffers. */
typedef struct {
    iv_object buffer;
    uint64_t offset;            /* in bytes, like the size */
    uint64_t size;
    uint32_t format;            /* 0: none */
    uint32_t writable;
    iv_object counter;          /* 0, or the buffer that holds the number of items */
    uint64_t counter_offset;
    iv_descriptor descriptor;   /* out */
} iv_buffer_view_create_params;

/* A view shows some levels and layers of a texture to shaders. It lives as long as the texture. */
typedef struct {
    iv_object texture;
    uint32_t kind;
    uint32_t format;            /* the stencil values of a depth buffer have a format of their own */
    uint32_t first_level;
    uint32_t levels;
    uint32_t first_layer;
    uint32_t layers;            /* 6 for each cube */
    uint32_t mapping;           /* the order of the colours, a D3D12_SHADER_COMPONENT_MAPPING number */
    uint32_t writable;          /* 1: the mapping is the usual one, and there is one level */
    float smallest_level;       /* shaders use no level larger than this one, counted from first_level */
    uint32_t reserved;
    iv_descriptor descriptor;   /* out */
} iv_texture_view_create_params;

enum { IV_ADDRESS_WRAP = 1, IV_ADDRESS_MIRROR = 2, IV_ADDRESS_CLAMP = 3, IV_ADDRESS_BORDER = 4, IV_ADDRESS_MIRROR_ONCE = 5 }; /* the numbers of D3D12_TEXTURE_ADDRESS_MODE */
enum { IV_BORDER_TRANSPARENT = 0, IV_BORDER_BLACK = 1, IV_BORDER_WHITE = 2 }; /* the numbers of D3D12_STATIC_BORDER_COLOR. Metal has no others */

/* Samplers live as long as the device. Equal ones are shared. */
typedef struct {
    iv_object device;
    uint32_t linear_min, linear_mag, linear_mip;
    uint32_t anisotropy;        /* 1: none */
    uint32_t address_u, address_v, address_w;
    float min_lod, max_lod, lod_bias;
    uint32_t border;            /* the colour outside of the texture, only for IV_ADDRESS_BORDER */
    uint32_t comparison;        /* 0: none, or a D3D12_COMPARISON_FUNC number. The shader compares a depth, as for shadows */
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
    char name[56];              /* the semantic in lower case with its number, such as texcoord0 */
    uint32_t name_length;       /* without the number */
    uint32_t format;
    uint32_t slot;
    uint32_t offset;
    uint32_t per_instance;      /* 0: each vertex has a value. 1: each instance, or several together */
    uint32_t step;              /* how many instances share a value. 0: all of them */
} iv_input_element;

/* How a new colour is mixed with the one that is there: source * factor, operation, target * factor. The factors are
 * D3D12_BLEND numbers and the operations D3D12_BLEND_OP numbers. */
typedef struct {
    uint32_t enabled;
    uint32_t source, target, operation;                   /* for red, green and blue */
    uint32_t source_alpha, target_alpha, alpha_operation;
    uint32_t reserved;
} iv_blend;

typedef struct {
    uint32_t format;            /* 0: no render target at this place */
    uint32_t write_mask;        /* red 1, green 2, blue 4, alpha 8 */
    iv_blend blend;
} iv_pipeline_target;

/* What a stencil test compares, and what it does with the number of the pixel. D3D12_STENCIL_OP and _COMPARISON_FUNC. */
typedef struct {
    uint32_t fail, depth_fail, pass, compare;
} iv_stencil_face;

enum { IV_MAX_TARGETS = 8 };

typedef struct {
    iv_object device;
    iv_address vertex_shader;   /* DXIL containers */
    uint64_t vertex_shader_size;
    iv_address pixel_shader;    /* 0: none, so only depth is written */
    uint64_t pixel_shader_size;
    iv_address geometry_shader; /* 0: none. It gets whole points or triangles and makes new ones */
    uint64_t geometry_shader_size;
    iv_address root_signature;  /* a serialized root signature */
    uint64_t root_signature_size;
    iv_pipeline_target targets[IV_MAX_TARGETS];
    uint32_t samples;           /* for each pixel, the same as in the targets */
    uint32_t alpha_to_coverage; /* 1: the alpha of a pixel says how many of its samples are drawn */
    uint32_t wireframe;         /* 1: only the edges of triangles */
    int32_t depth_bias;         /* moves the depth, against shadows on the surface that casts them */
    float depth_bias_clamp, depth_bias_slope;
    uint32_t stencil;           /* 1: with a stencil test, which depth_format must allow */
    uint32_t stencil_read_mask, stencil_write_mask;
    iv_stencil_face front, back;
    uint32_t cull_mode;
    uint32_t front_counter_clockwise;
    uint32_t depth_clip;
    uint32_t depth_format;      /* 0: neither a depth nor a stencil test, and the depth buffer stays as it is */
    uint32_t depth_write;
    uint32_t depth_compare;     /* a D3D12_COMPARISON_FUNC number */
    uint32_t topology;          /* what is drawn, a D3D12_PRIMITIVE_TOPOLOGY_TYPE number */
    uint32_t reserved;
    uint32_t input_count;
    uint32_t reserved2;
    iv_address inputs;          /* iv_input_element[input_count] */
    iv_address saved;           /* 0, or what IV_PIPELINE_SAVE gave for the same shaders. Then this is faster */
    uint64_t saved_size;
    iv_object pipeline;         /* out */
    char message[256];          /* out: why it failed */
} iv_pipeline_create_params;

typedef struct {
    iv_object device;
    iv_address shader;          /* a DXIL container */
    uint64_t shader_size;
    iv_address root_signature;
    uint64_t root_signature_size;
    iv_address saved;           /* as for drawing */
    uint64_t saved_size;
    iv_object pipeline;         /* out */
    char message[256];          /* out: why it failed */
} iv_compute_pipeline_create_params;

/* The converted shaders of a pipeline of either kind, so that the program can keep them in a file. This works for a while
 * after the pipeline was made, and fails with IV_ERROR_UNSUPPORTED later. */
typedef struct {
    iv_object pipeline;
    iv_address memory;          /* where to write it, or 0 to ask only for the size */
    uint64_t size;              /* in: of the memory. out: of the data */
} iv_pipeline_save_params;

/* ---- Queries: questions to the GPU, whose answers are 64-bit numbers ---- */

enum {
    IV_QUERY_PIXELS = 0,        /* how many pixels passed the depth test between begin and end */
    IV_QUERY_TIME = 1           /* when all work before the end was done */
};

typedef struct {
    iv_object device;
    uint32_t type;
    uint32_t count;
    iv_object heap;             /* out */
} iv_query_heap_create_params;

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

/* For many waits at once. The backend cannot call the frontend, so one thread of the frontend asks for what has happened.
 * IV_FENCE_WATCH returns at once. IV_FENCE_NEXT blocks until some watched fence has its value or its device is lost, and
 * gives back the ticket that came with it, each one once. */
typedef struct {
    iv_object fence;            /* may be released afterwards */
    uint64_t value;
    uint64_t ticket;            /* any number */
} iv_fence_watch_params;

typedef struct {
    uint64_t ticket;            /* out */
} iv_fence_next_params;

typedef struct {
    iv_object queue;
    iv_object fence;
    uint64_t value;
} iv_queue_signal_params, iv_queue_wait_params;

/* ---- Swap chains ---- */

enum { IV_MAX_BACK_BUFFERS = 16 };
enum { IV_SCALING_STRETCH = 0, IV_SCALING_NONE = 1 }; /* the numbers of DXGI_SCALING */

typedef struct {
    iv_object queue;
    uint64_t window;            /* the program's HWND */
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t scaling;           /* for a picture and a window of different sizes. NONE: at the top left, with black around */
    iv_object swapchain;        /* out */
} iv_swapchain_create_params;

/* Shows a texture in the window. The texture can be used again right after the call. */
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
    IV_CMD_COPY_BUFFER_TO_TEXTURE,
    IV_CMD_BARRIER,
    IV_CMD_DISPATCH,
    IV_CMD_EXECUTE_INDIRECT,
    IV_CMD_CLEAR_WRITABLE,
    IV_CMD_BEGIN_QUERY,
    IV_CMD_END_QUERY,
    IV_CMD_RESOLVE_QUERIES,
    IV_CMD_SET_BLEND_FACTOR,
    IV_CMD_SET_PREDICATION,
    IV_CMD_SET_STENCIL,
    IV_CMD_COPY_TEXTURE,
    IV_CMD_RESOLVE
};

/* Every command starts with this. The size is that of the whole struct, always a multiple of 8. */
typedef struct {
    uint32_t type;
    uint32_t size;
} iv_cmd_header;

/* The part of a texture that draws and clears change: one level, and one or more layers. For a 3D texture, a layer is one
 * step into the depth. With several layers, a shader says which one each triangle goes to. */
typedef struct {
    iv_object texture;          /* 0: none */
    uint32_t format;            /* how the numbers are written. Only for a texture without a type can it be another one */
    uint32_t level;
    uint32_t layer, layers;
} iv_target;
typedef struct { int32_t left, top, right, bottom; } iv_rectangle;

typedef struct { iv_cmd_header header; iv_target targets[IV_MAX_TARGETS]; iv_target depth; } iv_cmd_set_target;
typedef struct {
    iv_cmd_header header;
    iv_target target;
    float color[4];
    uint32_t whole, reserved;   /* 1: everything. 0: only the rectangle */
    iv_rectangle rectangle;
} iv_cmd_clear_target;
typedef struct { iv_cmd_header header; iv_object pipeline; } iv_cmd_set_pipeline;  /* for drawing or for calculations */
typedef struct { iv_cmd_header header; float x, y, width, height, min_depth, max_depth; } iv_cmd_set_viewport;
typedef struct { iv_cmd_header header; int32_t left, top, right, bottom; } iv_cmd_set_scissor;
typedef struct { iv_cmd_header header; uint32_t topology, reserved; } iv_cmd_set_topology; /* a D3D_PRIMITIVE_TOPOLOGY number */
typedef struct {
    iv_cmd_header header;
    uint32_t vertex_count, instance_count, first_vertex, first_instance;
} iv_cmd_draw;
enum { IV_CLEAR_DEPTH = 1, IV_CLEAR_STENCIL = 2 };
typedef struct {
    iv_cmd_header header;
    iv_target target;
    float depth;
    uint32_t stencil;
    uint32_t what;              /* IV_CLEAR_ */
    uint32_t whole;             /* as for a target */
    iv_rectangle rectangle;
} iv_cmd_clear_depth;
typedef struct { iv_cmd_header header; uint32_t front, back; } iv_cmd_set_stencil;  /* the numbers that stencil tests compare with */
typedef struct {
    iv_cmd_header header;
    uint32_t size;
    uint32_t compute;           /* 0: for drawing, 1: for calculations. Both are remembered separately */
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
    uint32_t slice_pitch;       /* bytes from one picture of a 3D texture to the next */
    uint32_t level, layer;
    uint32_t x, y, z, width, height, depth; /* in the texture */
    uint32_t stencil;           /* 1: the stencil values of a depth buffer, instead of its depth */
    uint32_t reserved;
} iv_cmd_copy_texture_to_buffer, iv_cmd_copy_buffer_to_texture;

/* From one texture to another, in formats of the same family. Of a depth buffer, both parts are copied. */
typedef struct {
    iv_cmd_header header;
    iv_object to, from;
    uint32_t to_level, to_layer, to_x, to_y, to_z;
    uint32_t from_level, from_layer, from_x, from_y, from_z;
    uint32_t width, height, depth;
    uint32_t layers;            /* that many, one after another */
} iv_cmd_copy_texture;

/* Turns the samples of each pixel into one colour. */
typedef struct {
    iv_cmd_header header;
    iv_target to, from;
} iv_cmd_resolve;

/* What shaders wrote before must be there for everything after. The same for resources that share memory. */
typedef struct { iv_cmd_header header; uint32_t shared_memory, reserved; } iv_cmd_barrier;
typedef struct { iv_cmd_header header; uint32_t groups[3], reserved; } iv_cmd_dispatch;

/* Commands that lie in a buffer, where the GPU may have written them. Each one is a row of 32-bit numbers: values for the
 * root arguments, and at last the numbers of a draw, an indexed draw or a dispatch, as Direct3D and Metal both lay them out. */
enum { IV_INDIRECT_DRAW = 0, IV_INDIRECT_DRAW_INDEXED = 1, IV_INDIRECT_DISPATCH = 2 };
enum { IV_MAX_ARGUMENT_CHANGES = 64 };
typedef struct {
    uint32_t from;              /* the place in the command, and the places below, count 32-bit numbers */
    uint32_t to;                /* in the root arguments */
    uint32_t count;
} iv_argument_change;
typedef struct {
    iv_cmd_header header;
    iv_object commands;         /* a buffer */
    uint64_t commands_offset;
    iv_object count;            /* a buffer with the number of commands, or 0: always max_count */
    uint64_t count_offset;
    uint32_t kind;
    uint32_t max_count;
    uint32_t stride;            /* bytes from one command to the next */
    uint32_t numbers_offset;    /* where the draw or dispatch is in a command, in bytes */
    uint32_t change_count;
    uint32_t reserved;
    iv_argument_change changes[IV_MAX_ARGUMENT_CHANGES];
} iv_cmd_execute_indirect;

typedef struct {
    iv_cmd_header header;
    iv_object resource;         /* a buffer or a texture */
    iv_descriptor descriptor;   /* the writable view of it to clear */
    uint32_t is_float;          /* 0: the values are written as they are, 1: they are floats to convert */
    uint32_t reserved;
    uint32_t values[4];
} iv_cmd_clear_writable;

typedef struct { iv_cmd_header header; iv_object heap; uint32_t index, reserved; } iv_cmd_begin_query, iv_cmd_end_query;
typedef struct {
    iv_cmd_header header;
    iv_object heap;
    uint32_t first, count;
    iv_object buffer;
    uint64_t buffer_offset;
    uint32_t yes_or_no;         /* 1: only 0 or 1 instead of the number */
    uint32_t reserved;
} iv_cmd_resolve_queries;

typedef struct { iv_cmd_header header; float factor[4]; } iv_cmd_set_blend_factor;

/* From here on, the GPU skips draws and calculations when the 64-bit number in the buffer is 0, or when it is not. It
 * reads the number once, now. Clears and copies must not follow while this is on. */
typedef struct {
    iv_cmd_header header;
    iv_object buffer;           /* 0: skip nothing any more */
    uint64_t offset;            /* a multiple of 8 */
    uint32_t skip_when_zero;    /* 0: skip when it is not zero */
    uint32_t reserved;
} iv_cmd_set_predication;

#ifdef __cplusplus
}

/* A changed size means that Windows and macOS would read different things. */
static_assert(sizeof(iv_device_create_params) == 88 && sizeof(iv_buffer_create_params) == 64);
static_assert(sizeof(iv_texture_create_params) == 72 && sizeof(iv_pipeline_create_params) == 792);
static_assert(sizeof(iv_descriptor) == 24 && sizeof(iv_texture_view_create_params) == 72 && sizeof(iv_sampler_create_params) == 80);
static_assert(sizeof(iv_root_signature_layout_params) == 544 && sizeof(iv_input_element) == 80);
static_assert(sizeof(iv_cmd_set_root_arguments) == 528 && sizeof(iv_cmd_draw_indexed) == 32 && sizeof(iv_cmd_set_index_buffer) == 32);
static_assert(sizeof(iv_fence_watch_params) == 24 && sizeof(iv_fence_next_params) == 8);
static_assert(sizeof(iv_queue_signal_params) == 24 && sizeof(iv_swapchain_create_params) == 40);
static_assert(sizeof(iv_swapchain_present_params) == 24 && sizeof(iv_queue_submit_params) == 24);
static_assert(sizeof(iv_cmd_clear_target) == 72 && sizeof(iv_target) == 24 && sizeof(iv_cmd_set_target) == 224 && sizeof(iv_cmd_set_viewport) == 32 && sizeof(iv_cmd_draw) == 24);
static_assert(sizeof(iv_cmd_copy_texture_to_buffer) == 80 && sizeof(iv_cmd_copy_texture) == 80 && sizeof(iv_cmd_resolve) == 56 && sizeof(iv_cmd_clear_depth) == 64);
static_assert(sizeof(iv_buffer_view_create_params) == 72 && sizeof(iv_compute_pipeline_create_params) == 320 && sizeof(iv_pipeline_save_params) == 24);
static_assert(sizeof(iv_query_heap_create_params) == 24 && sizeof(iv_device_clock_params) == 24);
static_assert(sizeof(iv_cmd_execute_indirect) == 832 && sizeof(iv_cmd_clear_writable) == 64 && sizeof(iv_cmd_dispatch) == 24);
static_assert(sizeof(iv_cmd_begin_query) == 24 && sizeof(iv_cmd_resolve_queries) == 48);
static_assert(sizeof(iv_heap_create_params) == 32 && sizeof(iv_texture_size_params) == 88 && sizeof(iv_set_resident_params) == 24 && sizeof(iv_device_memory_params) == 24);
static_assert(sizeof(iv_blend) == 32 && sizeof(iv_cmd_set_blend_factor) == 24 && sizeof(iv_cmd_set_predication) == 32);
#endif
#endif
