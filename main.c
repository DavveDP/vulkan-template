#include <assert.h>
#include <stdint.h>
#include <vulkan/vulkan.h>
#include <GLFW/glfw3.h>
#include <stdio.h>
#include "vulkan/vulkan_core.h"
#include "vulkan_utils.h"

#define LENGTH(Arr) (sizeof(Arr) / sizeof(*Arr))

void print_glfw_error() {
    const char* desc;
    int code = glfwGetError(&desc);
    if (desc) {
        printf("GLFW error %d: %s\n", code, desc);
    }
}

int g_exit_code = 0;

int main() {
    int major, minor, rev;
    glfwGetVersion(&major,&minor,&rev);
    printf("Using GLFW version %d.%d.%d\n", major, minor, rev);
    if (!glfwInit()) {
        print_glfw_error();
        return 1;
    }

    // create vulkan instance
    uint32_t n_extensions;
    const char** instance_extension_names = glfwGetRequiredInstanceExtensions(&n_extensions);

    VkInstance instance;
    VkResult res = vkCreateInstance(&(VkInstanceCreateInfo){
            .sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,
            .pApplicationInfo = &(VkApplicationInfo) {
                .sType = VK_STRUCTURE_TYPE_APPLICATION_INFO,
                .pApplicationName = "Cube Test",
                .applicationVersion = VK_MAKE_VERSION(0, 0, 0),
                .pEngineName = "No Engine",
                .engineVersion = VK_MAKE_VERSION(0, 0, 0),
                .apiVersion = VK_API_VERSION_1_0
            },
            .enabledLayerCount = LENGTH(g_validation_layer_names),
            .ppEnabledLayerNames = g_validation_layer_names,
            .enabledExtensionCount = n_extensions,
            .ppEnabledExtensionNames = instance_extension_names
            }, 
            NULL, &instance);
    assert(res == VK_SUCCESS);

    glfwWindowHint(GLFW_CLIENT_API, GLFW_NO_API);
    GLFWwindow* window = glfwCreateWindow(400, 800, "This is the title", NULL, NULL);
    VkSurfaceKHR surface;
    VkResult err = glfwCreateWindowSurface(instance, window, NULL, &surface);
    assert(err == VK_SUCCESS);

    // physical device + logical device
    PhysicalDeviceList device_list;
    res = vk_enumerate_valid_devices(instance, surface, &device_list);
    assert(res == VK_SUCCESS);
    assert(device_list.count > 0);

    uint32_t selected = 0;
    for (uint32_t i = 0; i < device_list.count; i++) {
        if (device_list.items[i].props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) {
            selected = i;
            break;
        }
    }
    printf("Using device: %s\n", device_list.items[selected].props.deviceName);

    // init now that we have selected device and all platform stuff is defined
    VkCtx ctx;
    res = vk_init(instance, surface, device_list.items + selected, &ctx);
    assert(res == VK_SUCCESS);

    while (!glfwWindowShouldClose(window)) {
        // render
        glfwPollEvents();
    }

exit:
    glfwTerminate();
    return g_exit_code;
}
