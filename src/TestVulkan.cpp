#include "Common.h"

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_win32.h>

#include "Shaders/VulkanVertexSpv.h"
#include "Shaders/VulkanFragmentSpv.h"

#include <algorithm>
#include <cstring>
#include <vector>

bool g_vulkanKeepLoaded = false;

namespace {
constexpr uint64_t kGpuTimeoutNs = 10000000000ULL;
constexpr float kOceanSteps = 192;
constexpr float kCloudSteps = 192;
VkInstance g_keeperInstance = VK_NULL_HANDLE; // -VulkanKeepLoaded: never destroyed

// Which of the DLLs in the Vulkan path are loaded, with base addresses to match against crash dumps.
std::wstring LoadedVulkanModules() {
    std::wstring list;
    for (const wchar_t* name : {L"vulkan-1.dll", L"vulkan_dzn.dll", L"dzn_layer.dll", L"dxil.dll", L"dxilconv.dll",
                                L"nvogla64.dll"}) {
        HMODULE module = GetModuleHandleW(name);
        list += (list.empty() ? L"" : L", ") +
                (module ? Format(L"%s@0x%llX", name, static_cast<unsigned long long>(reinterpret_cast<ULONG_PTR>(module)))
                        : Format(L"%s not loaded", name));
    }
    return list;
}

std::wstring VkError(const wchar_t* call, VkResult result) {
    const wchar_t* name = L"";
    switch (result) {
    case VK_TIMEOUT: name = L" (timeout / possible GPU hang)"; break;
    case VK_ERROR_DEVICE_LOST: name = L" (VK_ERROR_DEVICE_LOST / possible TDR)"; break;
    case VK_ERROR_OUT_OF_HOST_MEMORY: name = L" (out of host memory)"; break;
    case VK_ERROR_OUT_OF_DEVICE_MEMORY: name = L" (out of device memory)"; break;
    case VK_ERROR_INITIALIZATION_FAILED: name = L" (initialization failed)"; break;
    case VK_ERROR_SURFACE_LOST_KHR: name = L" (window surface lost)"; break;
    default: break;
    }
    return Format(L"%s failed: VkResult %d%s", call, result, name);
}

bool Check(VkResult result, const wchar_t* call, std::wstring& error) {
    if (result == VK_SUCCESS) return true;
    error = VkError(call, result);
    return false;
}

template <typename T, typename Fn>
VkResult Enumerate(Fn fn, std::vector<T>& values) {
    VkResult result;
    do {
        uint32_t count = 0;
        result = fn(&count, nullptr);
        if (result != VK_SUCCESS) return result;
        values.resize(count);
        if (!count) return VK_SUCCESS;
        result = fn(&count, values.data());
        values.resize(count);
    } while (result == VK_INCOMPLETE);
    return result;
}

bool HasExtension(const std::vector<VkExtensionProperties>& extensions, const char* name) {
    for (const auto& extension : extensions)
        if (std::strcmp(extension.extensionName, name) == 0) return true;
    return false;
}

#define INSTANCE_FUNCTIONS(X) \
    X(DestroyInstance) X(EnumeratePhysicalDevices) X(GetPhysicalDeviceProperties) \
    X(GetPhysicalDeviceQueueFamilyProperties) X(EnumerateDeviceExtensionProperties) \
    X(CreateWin32SurfaceKHR) X(DestroySurfaceKHR) X(GetPhysicalDeviceSurfaceSupportKHR) \
    X(GetPhysicalDeviceSurfaceCapabilitiesKHR) X(GetPhysicalDeviceSurfaceFormatsKHR) \
    X(CreateDevice) X(GetDeviceProcAddr)

#define DEVICE_FUNCTIONS(X) \
    X(DestroyDevice) X(DeviceWaitIdle) X(GetDeviceQueue) X(CreateSwapchainKHR) X(DestroySwapchainKHR) \
    X(GetSwapchainImagesKHR) X(AcquireNextImageKHR) X(QueuePresentKHR) \
    X(CreateImageView) X(DestroyImageView) X(CreateRenderPass) X(DestroyRenderPass) \
    X(CreateFramebuffer) X(DestroyFramebuffer) X(CreateShaderModule) X(DestroyShaderModule) \
    X(CreatePipelineLayout) X(DestroyPipelineLayout) X(CreateGraphicsPipelines) X(DestroyPipeline) \
    X(CreateCommandPool) X(DestroyCommandPool) X(AllocateCommandBuffers) X(ResetCommandBuffer) \
    X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass) \
    X(CmdBindPipeline) X(CmdPushConstants) X(CmdSetViewport) X(CmdSetScissor) X(CmdDraw) \
    X(CreateSemaphore) X(DestroySemaphore) X(CreateFence) X(DestroyFence) X(WaitForFences) \
    X(ResetFences) X(QueueSubmit)

struct Vulkan {
    HMODULE library = nullptr;
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
    PFN_vkCreateInstance CreateInstance = nullptr;
    PFN_vkEnumerateInstanceExtensionProperties EnumerateInstanceExtensionProperties = nullptr;
    PFN_vkEnumerateInstanceLayerProperties EnumerateInstanceLayerProperties = nullptr;
#define DECLARE(name) PFN_vk##name name = nullptr;
    INSTANCE_FUNCTIONS(DECLARE)
    DEVICE_FUNCTIONS(DECLARE)
#undef DECLARE

    VkInstance instance = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    VkPhysicalDeviceProperties properties{};
    uint32_t queueFamily = 0;
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    VkExtent2D extent{};
    LONG windowWidth = 0, windowHeight = 0;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
    std::vector<VkSemaphore> rendered;

    Vulkan() = default;
    Vulkan(const Vulkan&) = delete;
    Vulkan& operator=(const Vulkan&) = delete;

    ~Vulkan() {
        if (device) {
            if (DeviceWaitIdle) {
                VkResult result = DeviceWaitIdle(device);
                if (result != VK_SUCCESS) Log(L"%s", VkError(L"vkDeviceWaitIdle during cleanup", result).c_str());
            }
            DestroySwapchain();
            if (acquired) DestroySemaphore(device, acquired, nullptr);
            if (fence) DestroyFence(device, fence, nullptr);
            if (commandPool) DestroyCommandPool(device, commandPool, nullptr);
            if (DestroyDevice) DestroyDevice(device, nullptr);
        }
        if (surface) DestroySurfaceKHR(instance, surface, nullptr);
        if (instance && DestroyInstance) DestroyInstance(instance, nullptr);
        if (library) FreeLibrary(library);
    }

    template <typename T>
    bool Load(T& fn, PFN_vkVoidFunction address, const char* name, std::wstring& error) {
        fn = reinterpret_cast<T>(address);
        if (fn) return true;
        error = L"Vulkan runtime is missing " + Widen(name);
        return false;
    }

    Outcome OpenInstance(std::wstring& error) {
        library = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) {
            DWORD code = GetLastError();
            error = Format(L"Vulkan runtime unavailable for this app architecture (loader error %lu)", code);
            return code == ERROR_MOD_NOT_FOUND || code == ERROR_BAD_EXE_FORMAT ? Outcome::Skip : Outcome::Fail;
        }
        GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(library, "vkGetInstanceProcAddr"));
        if (!GetInstanceProcAddr) {
            error = L"Vulkan loader is missing vkGetInstanceProcAddr";
            return Outcome::Fail;
        }
        if (!Load(CreateInstance, GetInstanceProcAddr(nullptr, "vkCreateInstance"), "vkCreateInstance", error) ||
            !Load(EnumerateInstanceExtensionProperties,
                  GetInstanceProcAddr(nullptr, "vkEnumerateInstanceExtensionProperties"),
                  "vkEnumerateInstanceExtensionProperties", error) ||
            !Load(EnumerateInstanceLayerProperties, GetInstanceProcAddr(nullptr, "vkEnumerateInstanceLayerProperties"),
                  "vkEnumerateInstanceLayerProperties", error))
            return Outcome::Fail;

        std::vector<VkExtensionProperties> extensions;
        if (!Check(Enumerate<VkExtensionProperties>(
                       [&](uint32_t* n, VkExtensionProperties* p) {
                           return EnumerateInstanceExtensionProperties(nullptr, n, p);
                       }, extensions), L"vkEnumerateInstanceExtensionProperties", error))
            return Outcome::Fail;
        const char* required[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
        for (const char* name : required) {
            if (!HasExtension(extensions, name)) {
                error = L"Vulkan runtime does not support " + Widen(name);
                return Outcome::Skip;
            }
        }
        VkApplicationInfo app{};
        app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        app.pApplicationName = "GraphicsTest";
        app.apiVersion = VK_API_VERSION_1_0;
        VkInstanceCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        info.pApplicationInfo = &app;
        info.enabledExtensionCount = 2;
        info.ppEnabledExtensionNames = required;
        VkResult result = CreateInstance(&info, nullptr, &instance);
        if (!Check(result, L"vkCreateInstance", error))
            return result == VK_ERROR_INCOMPATIBLE_DRIVER ? Outcome::Skip : Outcome::Fail;
        if (g_vulkanKeepLoaded && !g_keeperInstance) {
            // A second instance that is never destroyed keeps the loader from unloading its drivers and layers,
            // and an extra loader reference keeps vulkan-1.dll itself loaded.
            if (CreateInstance(&info, nullptr, &g_keeperInstance) == VK_SUCCESS &&
                LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32))
                Log(L"Vulkan: keeping the loader, drivers and layers loaded for the rest of the run (-VulkanKeepLoaded)");
            else
                Log(L"WARNING: -VulkanKeepLoaded could not create the keep-alive Vulkan instance");
        }
#define LOAD_INSTANCE(name) \
        if (!Load(name, GetInstanceProcAddr(instance, "vk" #name), "vk" #name, error)) return Outcome::Fail;
        INSTANCE_FUNCTIONS(LOAD_INSTANCE)
#undef LOAD_INSTANCE
        return Outcome::Pass;
    }

    Outcome OpenDevice(HWND hwnd, std::wstring& error) {
        VkWin32SurfaceCreateInfoKHR surfaceInfo{};
        surfaceInfo.sType = VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR;
        surfaceInfo.hinstance = GetModuleHandleW(nullptr);
        surfaceInfo.hwnd = hwnd;
        if (!Check(CreateWin32SurfaceKHR(instance, &surfaceInfo, nullptr, &surface),
                   L"vkCreateWin32SurfaceKHR", error)) return Outcome::Fail;
        std::vector<VkPhysicalDevice> devices;
        if (!Check(Enumerate<VkPhysicalDevice>(
                       [&](uint32_t* n, VkPhysicalDevice* p) { return EnumeratePhysicalDevices(instance, n, p); },
                       devices), L"vkEnumeratePhysicalDevices", error)) return Outcome::Fail;
        int bestScore = -1;
        for (VkPhysicalDevice candidate : devices) {
            VkPhysicalDeviceProperties props{};
            GetPhysicalDeviceProperties(candidate, &props);
            if (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU) continue;
            std::vector<VkExtensionProperties> extensions;
            if (!Check(Enumerate<VkExtensionProperties>(
                           [&](uint32_t* n, VkExtensionProperties* p) {
                               return EnumerateDeviceExtensionProperties(candidate, nullptr, n, p);
                           }, extensions), L"vkEnumerateDeviceExtensionProperties", error)) return Outcome::Fail;
            if (!HasExtension(extensions, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) continue;
            uint32_t count = 0;
            GetPhysicalDeviceQueueFamilyProperties(candidate, &count, nullptr);
            std::vector<VkQueueFamilyProperties> families(count);
            GetPhysicalDeviceQueueFamilyProperties(candidate, &count, families.data());
            for (uint32_t i = 0; i < count; ++i) {
                VkBool32 supported = VK_FALSE;
                if (!Check(GetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &supported),
                           L"vkGetPhysicalDeviceSurfaceSupportKHR", error)) return Outcome::Fail;
                if (!families[i].queueCount || !(families[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) || !supported)
                    continue;
                int score = props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU ? 3 :
                            props.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
                if (score > bestScore) {
                    bestScore = score;
                    gpu = candidate;
                    properties = props;
                    queueFamily = i;
                }
            }
        }
        if (!gpu) {
            error = L"No Vulkan hardware GPU with Win32 graphics/presentation support";
            return Outcome::Skip;
        }
        float priority = 1;
        VkDeviceQueueCreateInfo queueInfo{};
        queueInfo.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueInfo.queueFamilyIndex = queueFamily;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        const char* extension = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
        VkDeviceCreateInfo deviceInfo{};
        deviceInfo.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.enabledExtensionCount = 1;
        deviceInfo.ppEnabledExtensionNames = &extension;
        if (!Check(CreateDevice(gpu, &deviceInfo, nullptr, &device), L"vkCreateDevice", error)) return Outcome::Fail;
#define LOAD_DEVICE(name) \
        if (!Load(name, GetDeviceProcAddr(device, "vk" #name), "vk" #name, error)) return Outcome::Fail;
        DEVICE_FUNCTIONS(LOAD_DEVICE)
#undef LOAD_DEVICE
        GetDeviceQueue(device, queueFamily, 0, &queue);
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = queueFamily;
        if (!Check(CreateCommandPool(device, &poolInfo, nullptr, &commandPool), L"vkCreateCommandPool", error))
            return Outcome::Fail;
        VkCommandBufferAllocateInfo alloc{};
        alloc.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        alloc.commandPool = commandPool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        if (!Check(AllocateCommandBuffers(device, &alloc, &command), L"vkAllocateCommandBuffers", error))
            return Outcome::Fail;
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (!Check(CreateFence(device, &fenceInfo, nullptr, &fence), L"vkCreateFence", error)) return Outcome::Fail;
        VkSemaphoreCreateInfo semaphoreInfo{};
        semaphoreInfo.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (!Check(CreateSemaphore(device, &semaphoreInfo, nullptr, &acquired), L"vkCreateSemaphore", error))
            return Outcome::Fail;
        return Outcome::Pass;
    }

    void DestroySwapchain() {
        for (VkSemaphore semaphore : rendered)
            if (semaphore) DestroySemaphore(device, semaphore, nullptr);
        rendered.clear();
        for (VkFramebuffer framebuffer : framebuffers)
            if (framebuffer) DestroyFramebuffer(device, framebuffer, nullptr);
        framebuffers.clear();
        if (pipeline) DestroyPipeline(device, pipeline, nullptr);
        if (layout) DestroyPipelineLayout(device, layout, nullptr);
        if (renderPass) DestroyRenderPass(device, renderPass, nullptr);
        pipeline = VK_NULL_HANDLE;
        layout = VK_NULL_HANDLE;
        renderPass = VK_NULL_HANDLE;
        for (VkImageView view : views)
            if (view) DestroyImageView(device, view, nullptr);
        views.clear();
        if (swapchain) DestroySwapchainKHR(device, swapchain, nullptr);
        swapchain = VK_NULL_HANDLE;
    }

    bool CreatePipeline(std::wstring& error) {
        VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
        VkPipelineLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges = &range;
        if (!Check(CreatePipelineLayout(device, &layoutInfo, nullptr, &layout), L"vkCreatePipelineLayout", error))
            return false;

        VkShaderModule modules[2]{};
        const uint32_t* code[] = {kVulkanVertexSpv, kVulkanFragmentSpv};
        const size_t sizes[] = {sizeof(kVulkanVertexSpv), sizeof(kVulkanFragmentSpv)};
        for (int i = 0; i < 2; ++i) {
            VkShaderModuleCreateInfo moduleInfo{};
            moduleInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            moduleInfo.codeSize = sizes[i];
            moduleInfo.pCode = code[i];
            if (!Check(CreateShaderModule(device, &moduleInfo, nullptr, &modules[i]), L"vkCreateShaderModule", error)) {
                if (modules[0]) DestroyShaderModule(device, modules[0], nullptr);
                return false;
            }
        }
        VkPipelineShaderStageCreateInfo stages[2]{};
        for (int i = 0; i < 2; ++i) {
            stages[i].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
            stages[i].stage = i == 0 ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
            stages[i].module = modules[i];
            stages[i].pName = i == 0 ? "VSMain" : "PSMain";
        }
        VkPipelineVertexInputStateCreateInfo vertex{};
        vertex.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        VkPipelineInputAssemblyStateCreateInfo assembly{};
        assembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{};
        viewport.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewport.viewportCount = viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{};
        raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo samples{};
        samples.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blend{};
        blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                               VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo color{};
        color.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        color.attachmentCount = 1;
        color.pAttachments = &blend;
        const VkDynamicState states[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{};
        dynamic.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = states;
        VkGraphicsPipelineCreateInfo info{};
        info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        info.stageCount = 2;
        info.pStages = stages;
        info.pVertexInputState = &vertex;
        info.pInputAssemblyState = &assembly;
        info.pViewportState = &viewport;
        info.pRasterizationState = &raster;
        info.pMultisampleState = &samples;
        info.pColorBlendState = &color;
        info.pDynamicState = &dynamic;
        info.layout = layout;
        info.renderPass = renderPass;
        VkResult result = CreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline);
        for (VkShaderModule module : modules) DestroyShaderModule(device, module, nullptr);
        return Check(result, L"vkCreateGraphicsPipelines", error);
    }

    bool CreateSwapchain(HWND hwnd, std::wstring& error) {
        if (!Check(DeviceWaitIdle(device), L"vkDeviceWaitIdle before swapchain recreation", error)) return false;
        DestroySwapchain();
        VkSurfaceCapabilitiesKHR caps{};
        if (!Check(GetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps),
                   L"vkGetPhysicalDeviceSurfaceCapabilitiesKHR", error)) return false;
        std::vector<VkSurfaceFormatKHR> formats;
        if (!Check(Enumerate<VkSurfaceFormatKHR>(
                       [&](uint32_t* n, VkSurfaceFormatKHR* p) {
                           return GetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, n, p);
                       }, formats), L"vkGetPhysicalDeviceSurfaceFormatsKHR", error)) return false;
        if (formats.empty() || !(caps.supportedUsageFlags & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) {
            error = L"Vulkan surface has no color-renderable swapchain format";
            return false;
        }
        VkSurfaceFormatKHR format = formats.front();
        if (format.format == VK_FORMAT_UNDEFINED) format.format = VK_FORMAT_B8G8R8A8_UNORM;
        for (const auto& candidate : formats)
            if (candidate.format == VK_FORMAT_B8G8R8A8_UNORM &&
                candidate.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) format = candidate;
        RECT rc{};
        GetClientRect(hwnd, &rc);
        windowWidth = rc.right;
        windowHeight = rc.bottom;
        extent = caps.currentExtent;
        if (extent.width == UINT32_MAX) {
            extent.width = std::clamp(static_cast<uint32_t>((std::max)(1L, rc.right)),
                                      caps.minImageExtent.width, caps.maxImageExtent.width);
            extent.height = std::clamp(static_cast<uint32_t>((std::max)(1L, rc.bottom)),
                                       caps.minImageExtent.height, caps.maxImageExtent.height);
        }
        if (!extent.width || !extent.height) {
            error = L"Vulkan surface has zero size";
            return false;
        }
        uint32_t imageCount = caps.minImageCount + 1;
        if (caps.maxImageCount && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;
        VkSwapchainCreateInfoKHR info{};
        info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
        info.surface = surface;
        info.minImageCount = imageCount;
        info.imageFormat = format.format;
        info.imageColorSpace = format.colorSpace;
        info.imageExtent = extent;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        info.preTransform = caps.currentTransform;
        for (VkCompositeAlphaFlagBitsKHR alpha : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR,
                 VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
                 VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR})
            if (caps.supportedCompositeAlpha & alpha) { info.compositeAlpha = alpha; break; }
        info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        info.clipped = VK_TRUE;
        if (!Check(CreateSwapchainKHR(device, &info, nullptr, &swapchain), L"vkCreateSwapchainKHR", error)) return false;
        std::vector<VkImage> images;
        if (!Check(Enumerate<VkImage>(
                       [&](uint32_t* n, VkImage* p) { return GetSwapchainImagesKHR(device, swapchain, n, p); },
                       images), L"vkGetSwapchainImagesKHR", error)) return false;

        VkAttachmentDescription attachment{};
        attachment.format = format.format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo pass{};
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        pass.attachmentCount = 1;
        pass.pAttachments = &attachment;
        pass.subpassCount = 1;
        pass.pSubpasses = &subpass;
        pass.dependencyCount = 1;
        pass.pDependencies = &dependency;
        if (!Check(CreateRenderPass(device, &pass, nullptr, &renderPass), L"vkCreateRenderPass", error)) return false;
        if (!CreatePipeline(error)) return false;
        views.resize(images.size(), VK_NULL_HANDLE);
        framebuffers.resize(images.size(), VK_NULL_HANDLE);
        rendered.resize(images.size(), VK_NULL_HANDLE);
        for (size_t i = 0; i < images.size(); ++i) {
            VkImageViewCreateInfo view{};
            view.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            view.image = images[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format.format;
            view.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            view.subresourceRange.levelCount = view.subresourceRange.layerCount = 1;
            if (!Check(CreateImageView(device, &view, nullptr, &views[i]), L"vkCreateImageView", error)) return false;
            VkFramebufferCreateInfo framebuffer{};
            framebuffer.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            framebuffer.renderPass = renderPass;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &views[i];
            framebuffer.width = extent.width;
            framebuffer.height = extent.height;
            framebuffer.layers = 1;
            if (!Check(CreateFramebuffer(device, &framebuffer, nullptr, &framebuffers[i]),
                       L"vkCreateFramebuffer", error)) return false;
            // Presentation may outlive the submit fence; reuse its semaphore only after reacquiring this image.
            VkSemaphoreCreateInfo semaphore{};
            semaphore.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            if (!Check(CreateSemaphore(device, &semaphore, nullptr, &rendered[i]), L"vkCreateSemaphore", error))
                return false;
        }
        return true;
    }

    bool Record(uint32_t image, float time, std::wstring& error) {
        if (!Check(ResetCommandBuffer(command, 0), L"vkResetCommandBuffer", error)) return false;
        VkCommandBufferBeginInfo begin{};
        begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (!Check(BeginCommandBuffer(command, &begin), L"vkBeginCommandBuffer", error)) return false;
        VkClearValue clear{};
        VkRenderPassBeginInfo pass{};
        pass.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        pass.renderPass = renderPass;
        pass.framebuffer = framebuffers[image];
        pass.renderArea.extent = extent;
        pass.clearValueCount = 1;
        pass.pClearValues = &clear;
        CmdBeginRenderPass(command, &pass, VK_SUBPASS_CONTENTS_INLINE);
        CmdBindPipeline(command, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        VkViewport viewport{0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1};
        VkRect2D scissor{{0, 0}, extent};
        CmdSetViewport(command, 0, 1, &viewport);
        CmdSetScissor(command, 0, 1, &scissor);
        float constants[] = {time, static_cast<float>(extent.width) / extent.height, kOceanSteps, kCloudSteps};
        CmdPushConstants(command, layout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(constants), constants);
        CmdDraw(command, 3, 1, 0, 0);
        CmdEndRenderPass(command);
        return Check(EndCommandBuffer(command), L"vkEndCommandBuffer", error);
    }
};
#undef INSTANCE_FUNCTIONS
#undef DEVICE_FUNCTIONS

std::wstring GpuSummary(const VkPhysicalDeviceProperties& properties) {
    return Format(L"%s; Vulkan %u.%u.%u; driver 0x%08X", Widen(properties.deviceName).c_str(),
                  VK_VERSION_MAJOR(properties.apiVersion), VK_VERSION_MINOR(properties.apiVersion),
                  VK_VERSION_PATCH(properties.apiVersion), properties.driverVersion);
}
} // namespace

std::wstring VulkanSummary() {
    Vulkan vk;
    std::wstring error;
    if (vk.OpenInstance(error) != Outcome::Pass) return L"  " + error + L"\n";
    std::vector<VkPhysicalDevice> devices;
    if (!Check(Enumerate<VkPhysicalDevice>(
                   [&](uint32_t* n, VkPhysicalDevice* p) { return vk.EnumeratePhysicalDevices(vk.instance, n, p); },
                   devices), L"vkEnumeratePhysicalDevices", error)) return L"  " + error + L"\n";
    if (devices.empty()) return L"  No Vulkan devices found\n";
    std::wstring summary;
    for (VkPhysicalDevice device : devices) {
        VkPhysicalDeviceProperties properties{};
        vk.GetPhysicalDeviceProperties(device, &properties);
        summary += L"  " + GpuSummary(properties) +
                   (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU ? L" (software)\n" : L"\n");
    }
    std::vector<VkLayerProperties> layers;
    if (Enumerate<VkLayerProperties>([&](uint32_t* n, VkLayerProperties* p) { return vk.EnumerateInstanceLayerProperties(n, p); },
                                     layers) == VK_SUCCESS) {
        std::wstring names;
        for (const auto& layer : layers) names += (names.empty() ? L"" : L", ") + Widen(layer.layerName);
        summary += L"  Layers: " + (names.empty() ? std::wstring(L"none") : names) + L"\n";
    }
    for (const wchar_t* variable : {L"VK_LOADER_DRIVERS_DISABLE", L"VK_LOADER_LAYERS_DISABLE"}) {
        wchar_t value[256];
        if (GetEnvironmentVariableW(variable, value, _countof(value)))
            summary += Format(L"  %s=%s\n", variable, value);
    }
    summary += L"  Modules: " + LoadedVulkanModules() + L"\n";
    return summary;
}

TestResult RunVulkan(TestContext& ctx) {
    // Still loaded from earlier scenes? Without -VulkanKeepLoaded everything here should have been unloaded.
    Log(L"Vulkan modules before the scene: %s", LoadedVulkanModules().c_str());
    Vulkan vk;
    std::wstring error;
    Outcome outcome = vk.OpenInstance(error);
    if (outcome != Outcome::Pass) return outcome == Outcome::Skip ? Skipped(error) : Failed(error);
    outcome = vk.OpenDevice(ctx.hwnd, error);
    if (outcome != Outcome::Pass) return outcome == Outcome::Skip ? Skipped(error) : Failed(error);
    std::wstring gpu = GpuSummary(vk.properties);
    Log(L"Vulkan: %s", gpu.c_str());
    Log(L"Vulkan modules in the scene: %s", LoadedVulkanModules().c_str());
    Log(L"Vulkan storm: 24 wave components, %.0f ocean steps, %.0f cloud steps, self-shadowed cloud reflections",
        kOceanSteps, kCloudSteps);
    TestResult result;
    ULONGLONG start = GetTickCount64();
    bool recreate = true;
    while (ctx.ShouldContinue()) {
        RECT rc{};
        GetClientRect(ctx.hwnd, &rc);
        if (!rc.right || !rc.bottom || IsIconic(GetAncestor(ctx.hwnd, GA_ROOT))) {
            Sleep(16);
            continue;
        }
        if (!Check(vk.WaitForFences(vk.device, 1, &vk.fence, VK_TRUE, kGpuTimeoutNs),
                   L"vkWaitForFences", error)) return Failed(error + L"; " + gpu);
        if (recreate || rc.right != vk.windowWidth || rc.bottom != vk.windowHeight) {
            if (!vk.CreateSwapchain(ctx.hwnd, error)) return Failed(error + L"; " + gpu);
            recreate = false;
        }
        uint32_t image = 0;
        VkResult acquired = vk.AcquireNextImageKHR(vk.device, vk.swapchain, kGpuTimeoutNs,
                                                   vk.acquired, VK_NULL_HANDLE, &image);
        if (acquired == VK_ERROR_OUT_OF_DATE_KHR) { recreate = true; continue; }
        if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR)
            return Failed(VkError(L"vkAcquireNextImageKHR", acquired) + L"; " + gpu);
        if (!vk.Record(image, (GetTickCount64() - start) / 1000.0f, error))
            return Failed(error + L"; " + gpu);
        if (!Check(vk.ResetFences(vk.device, 1, &vk.fence), L"vkResetFences", error))
            return Failed(error + L"; " + gpu);
        VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submit{};
        submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &vk.acquired;
        submit.pWaitDstStageMask = &stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &vk.command;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &vk.rendered[image];
        if (!Check(vk.QueueSubmit(vk.queue, 1, &submit, vk.fence), L"vkQueueSubmit", error))
            return Failed(error + L"; " + gpu);
        VkPresentInfoKHR present{};
        present.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &vk.rendered[image];
        present.swapchainCount = 1;
        present.pSwapchains = &vk.swapchain;
        present.pImageIndices = &image;
        VkResult presented = vk.QueuePresentKHR(vk.queue, &present);
        if (presented != VK_SUCCESS && presented != VK_SUBOPTIMAL_KHR && presented != VK_ERROR_OUT_OF_DATE_KHR)
            return Failed(VkError(L"vkQueuePresentKHR", presented) + L"; " + gpu);
        recreate = acquired == VK_SUBOPTIMAL_KHR || presented == VK_SUBOPTIMAL_KHR ||
                   presented == VK_ERROR_OUT_OF_DATE_KHR;
        if (presented != VK_ERROR_OUT_OF_DATE_KHR) {
            ++result.work;
            ctx.FramePresented();
        }
    }
    if (!Check(vk.WaitForFences(vk.device, 1, &vk.fence, VK_TRUE, kGpuTimeoutNs), L"vkWaitForFences at finish", error) ||
        !Check(vk.DeviceWaitIdle(vk.device), L"vkDeviceWaitIdle at finish", error))
        return Failed(error + L"; " + gpu);
    if (!result.work && !ctx.stop->load()) return Failed(L"No Vulkan frames were presented; " + gpu);
    result.outcome = Outcome::Pass;
    double seconds = (GetTickCount64() - start) / 1000.0;
    result.details = Format(L"%s; hurricane ocean (24 waves, %.0f ocean steps, %.0f cloud steps); %llu frames, %.1f FPS",
                            gpu.c_str(), kOceanSteps, kCloudSteps, static_cast<unsigned long long>(result.work),
                            seconds > 0 ? result.work / seconds : 0.0);
    return result;
}
