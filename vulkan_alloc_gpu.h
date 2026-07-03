#include "vulkan/vulkan_core.h"
#include <stdint.h>
#include <vulkan/vulkan.h>
#include <assert.h>
    
#define align_up(ptr, mult) (typeof(ptr))(((uintptr_t)(ptr) + (mult) - 1) & ~(uintptr_t)((mult)-1))
#define align_down(ptr, mult) (typeof(ptr))((uintptr_t)(ptr) & ~(uintptr_t)((mult)-1))

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    uint64_t required_device_alignment;
    uint64_t size;
    uint64_t used;
    void* mapped; // NULL for device-local arenas
} GpuBufferArena;

typedef struct {
    GpuBufferArena* arena;
    void* mapped;
    uint64_t offset;
} GpuBufferAlloc;

uint32_t find_memory_type(VkPhysicalDevice phys_handle, VkPhysicalDeviceMemoryProperties* device_mem_props, uint32_t mem_type_bits, VkMemoryPropertyFlags req_mem_props, VkMemoryPropertyFlags preferred_not_props) {

    uint32_t fallback = -1;
    for (int i = 0; i < device_mem_props->memoryTypeCount; i++) {
        if ((mem_type_bits & (1 << i)) && 
            (device_mem_props->memoryTypes[i].propertyFlags & req_mem_props) == req_mem_props) {
            fallback = i;
            if ((device_mem_props->memoryTypes[i].propertyFlags & preferred_not_props) == 0) {
                return i;
            }
        }
    }
    return fallback;
}

GpuBufferArena gpu_buffer_arena_create(
        VkDevice device,
        VkPhysicalDevice phys_device,
        VkPhysicalDeviceMemoryProperties* mem_props,
        uint64_t size,
        VkBufferUsageFlags usage,
        VkMemoryPropertyFlags required_properties,
        VkMemoryPropertyFlags preffered_not_properties) // to avoid using eg BAR
{
    GpuBufferArena arena = { .size = size };

    VkBufferCreateInfo buf_info = {
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = size,
        .usage = usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE
    };
    vkCreateBuffer(device, &buf_info, NULL, &arena.buffer);

    VkMemoryRequirements reqs;
    vkGetBufferMemoryRequirements(device, arena.buffer, &reqs);
    arena.required_device_alignment = reqs.alignment;

    VkMemoryAllocateInfo mem_info = {  
        .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize = reqs.size, 
        .memoryTypeIndex = find_memory_type(phys_device, mem_props, reqs.memoryTypeBits, required_properties, preffered_not_properties)
    };
    vkAllocateMemory(device, &mem_info, NULL, &arena.memory);
    vkBindBufferMemory(device, arena.buffer, arena.memory, 0);

    if (required_properties & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
        vkMapMemory(device, arena.memory, 0, VK_WHOLE_SIZE, 0, &arena.mapped);
    }

    return arena;
}

void gpu_buffer_arena_reset(GpuBufferArena* arena) {
    arena->used = 0;
}

#define gpu_buffer_arena_alloc(H, size) (gpu_buffer_arena_alloc_aligned((H), (size), ((H)->required_device_alignment)))

GpuBufferAlloc gpu_buffer_arena_alloc_aligned(GpuBufferArena* arena, uint64_t size, uint64_t alignment) {
    uint64_t offset_aligned = align_up(arena->used, alignment);
    assert(offset_aligned + size <= arena->size);
    arena->used = offset_aligned + size;
    return (GpuBufferAlloc){ 
        .arena = arena, 
        .mapped = (void*)((uint8_t*)(arena->mapped) + offset_aligned), 
        .offset = offset_aligned };
}

GpuBufferAlloc gpu_buffer_arena_alloc_unaligned(GpuBufferArena* arena, uint64_t size) {
    GpuBufferAlloc result = { 
        .arena = arena, 
        .mapped = (void*)((uint8_t*)(arena->mapped) + arena->used), 
        .offset = arena->used
    };
    arena->used += size;
    return result;
}

typedef struct {
    VkDeviceMemory memory;
    uint64_t size;
    uint64_t used;
    uint32_t mem_type_index;
    uint64_t base_offset; // used for nested arenas
    void* mapped; // non-null if host-visible
} GpuArena;

typedef struct {
    GpuArena* arenas;
    uint32_t arena_count;
} GpuArenaPool;

typedef struct {
    GpuArena* arena; // could save mem by putting arena index here instead
    uint64_t size;
    uint64_t offset;
    void* mapped;
} GpuArenaAlloc;

GpuArenaAlloc gpu_arena_suballoc(GpuArena* arena, uint64_t size, uint64_t alignment) {
    uint64_t offset_aligned = align_up(arena->used, alignment);
    assert(offset_aligned + size <= arena->size);
    arena->used = offset_aligned + size;
    return (GpuArenaAlloc){ 
        .arena = arena, 
        .mapped = arena->mapped ? (void*)((uint8_t*)(arena->mapped) + offset_aligned) : NULL,
        .offset = arena->base_offset + offset_aligned };
}

void gpu_arena_init(GpuArenaPool* pool, VkDevice device, VkPhysicalDeviceMemoryProperties* device_mem_props, VkMemoryRequirements* mem_reqs, VkMemoryPropertyFlags req_mem_props, VkDeviceSize arena_size) {

    if (pool->arenas) {
        pool->arena_count = device_mem_props->memoryTypeCount;
    }

    for (uint32_t i = 0; i < device_mem_props->memoryTypeCount; i++) {
        if (!(mem_reqs->memoryTypeBits & (1u << i))) continue; // check the type is correct
        if ((device_mem_props->memoryTypes[i].propertyFlags & req_mem_props) != req_mem_props) continue; // check the properties too
        
        GpuArena* arena = &pool->arenas[i];

        assert(arena->memory == VK_NULL_HANDLE);
        VkMemoryAllocateInfo info = {
            .sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
            .allocationSize = arena_size,
            .memoryTypeIndex = i
        };
        VkResult res = vkAllocateMemory(device, &info, NULL, &arena->memory);
        assert(res == VK_SUCCESS);

        arena->size = arena_size;
        arena->used = 0;
        arena->mem_type_index = i;

        // map once if host-visible
        if (req_mem_props & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) {
            vkMapMemory(device, arena->memory, 0, VK_WHOLE_SIZE, 0, &arena->mapped);
        }
        return;
    }
    assert(0);
}

// TODO:
// create pool that manages all types of memory, the user inits by specifying exactly how much of each memory type it will use. The allocator than allocates that much upfront in arenas for each type
// expose methods for allocating+binding images and buffers.
// tagged fat struct maybe for simplicity, and thus optional buffer member
//
//
typedef enum {
    GPU_ALLOC_BUFFER,
    GPU_ALLOC_IMAGE
} GpuAllocType;

typedef struct {
    GpuAllocType type;
    VkDeviceMemory memory;
    void* host_mapped;
    VkBuffer buffer;
    VkImage image;
} GpuAlloc;

// usage:

// what about images that need to uploaded via staging? What does the usage pattern look like for them?


void gpu_arena_alloc_bind_image(GpuArenaAlloc* alloc, VkDevice device, VkImage image) {
    VkResult res = vkBindImageMemory(device, image, alloc->arena->memory, alloc->offset);
    assert(res == VK_SUCCESS);
}

// finds the right arena and asserts it to be initialized
GpuArenaAlloc gpu_arena_alloc(GpuArenaPool* pool, VkPhysicalDeviceMemoryProperties* device_mem_props, VkMemoryRequirements* mem_reqs, VkMemoryPropertyFlags req_mem_props) {
    for (uint32_t i = 0; i < device_mem_props->memoryTypeCount; i++) {
        if (!(mem_reqs->memoryTypeBits & (1u << i))) continue; // check the type is correct
        if ((device_mem_props->memoryTypes[i].propertyFlags & req_mem_props) != req_mem_props) continue; // check the properties too
        
        GpuArena* arena = &pool->arenas[i];

        assert(arena->memory != VK_NULL_HANDLE);
        return gpu_arena_suballoc(arena, mem_reqs->size, mem_reqs->alignment);
    }
    assert(0);
}

GpuArena gpu_arena_alloc_subarena(GpuArenaPool* pool, VkDevice device, VkPhysicalDeviceMemoryProperties* device_mem_props, VkMemoryRequirements* mem_reqs, VkMemoryPropertyFlags req_mem_props, VkDeviceSize subarena_size) {

    for (uint32_t i = 0; i < device_mem_props->memoryTypeCount; i++) {
        if (!(mem_reqs->memoryTypeBits & (1u << i))) continue; // check the type is correct
        if ((device_mem_props->memoryTypes[i].propertyFlags & req_mem_props) != req_mem_props) continue; // check the properties too

        GpuArena* parent = &pool->arenas[i];

        assert(parent->memory != VK_NULL_HANDLE);

        uint64_t offset_aligned = align_up(parent->used, mem_reqs->alignment);
        assert(offset_aligned + subarena_size <= parent->size);
        parent->used = offset_aligned + subarena_size;
        return (GpuArena){
            .memory = parent->memory,
                .size = subarena_size,
                .used = 0,
                .mem_type_index = i,
                .mapped = parent->mapped ? (uint8_t*)parent->mapped + offset_aligned : NULL,
                .base_offset = offset_aligned
        };
    }
    assert(0);
}

void gpu_arena_reset(GpuArena* arena) {
    arena->used = 0;
}
