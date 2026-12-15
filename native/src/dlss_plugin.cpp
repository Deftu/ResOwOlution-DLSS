#include "resowolution_provider_plugin.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <windows.h>

#include <nvsdk_ngx_helpers.h>
#include <nvsdk_ngx_helpers_vk.h>

struct RwnPluginContext {
    RwnPluginVulkan vulkan{};
    uint32_t maxRenderWidth = 0;
    uint32_t maxRenderHeight = 0;
    uint32_t displayWidth = 0;
    uint32_t displayHeight = 0;
    int featureFlags = 0;
    NVSDK_NGX_PerfQuality_Value quality = NVSDK_NGX_PerfQuality_Value_MaxQuality;
    uint32_t minRenderWidth = 0;
    uint32_t minRenderHeight = 0;
    uint32_t maxDynamicWidth = 0;
    uint32_t maxDynamicHeight = 0;
    NVSDK_NGX_Parameter* parameters = nullptr;
    NVSDK_NGX_Handle* feature = nullptr;
    PFN_vkCmdPipelineBarrier cmdPipelineBarrier = nullptr;
};

namespace {

constexpr const char* PROJECT_ID = "f1dc94cb-ec22-4195-8045-c2a83d600475";

class Error {
public:
    Error(char* buffer, size_t size) : buffer(buffer), size(size) {
        if (buffer && size > 0) {
            buffer[0] = '\0';
        }
    }

    void set(const char* format, ...) {
        if (!buffer || size == 0) {
            return;
        }
        va_list args;
        va_start(args, format);
        std::vsnprintf(buffer, size, format, args);
        va_end(args);
    }

    void ngx(const char* what, NVSDK_NGX_Result result) {
        set("%s failed (NGX result 0x%08X)", what, static_cast<unsigned int>(result));
    }

private:
    char* buffer;
    size_t size;
};

std::wstring widen(const char* text) {
    if (!text || !*text) {
        return {};
    }
    int length = MultiByteToWideChar(CP_UTF8, 0, text, -1, nullptr, 0);
    if (length <= 1) {
        return {};
    }
    std::wstring result(static_cast<size_t>(length - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text, -1, result.data(), length);
    return result;
}

struct Setup {
    std::wstring runtimeDirectory;
    std::wstring dataDirectory;
    std::string engineVersion;
    const wchar_t* paths[1] = {};
    NVSDK_NGX_FeatureCommonInfo commonInfo{};
    NVSDK_NGX_FeatureDiscoveryInfo discoveryInfo{};
};

struct DeviceEntry {
    VkDevice device;
    int references;
};

std::mutex stateMutex;
std::unique_ptr<Setup> currentSetup;
std::vector<DeviceEntry> devices;
std::vector<std::string> instanceExtensionNames;
std::vector<const char*> instanceExtensionPointers;
std::vector<std::string> deviceExtensionNames;
std::vector<const char*> deviceExtensionPointers;
VkPhysicalDeviceBufferDeviceAddressFeatures bufferDeviceAddressFeatures{};

const Setup* setupFor(const RwnPluginEnvironment* environment, Error& error) {
    if (!environment || !environment->runtimeDirectory || !*environment->runtimeDirectory) {
        error.set("The DLSS runtime folder was not provided");
        return nullptr;
    }
    std::wstring runtime = widen(environment->runtimeDirectory);
    std::wstring data = widen(environment->dataDirectory && *environment->dataDirectory ? environment->dataDirectory : environment->runtimeDirectory);
    std::string version = environment->engineVersion ? environment->engineVersion : "";
    if (currentSetup && currentSetup->runtimeDirectory == runtime && currentSetup->dataDirectory == data && currentSetup->engineVersion == version) {
        return currentSetup.get();
    }
    auto setup = std::make_unique<Setup>();
    setup->runtimeDirectory = std::move(runtime);
    setup->dataDirectory = std::move(data);
    setup->engineVersion = std::move(version);
    setup->paths[0] = setup->runtimeDirectory.c_str();
    setup->commonInfo.PathListInfo.Path = setup->paths;
    setup->commonInfo.PathListInfo.Length = 1;
    setup->commonInfo.LoggingInfo.MinimumLoggingLevel = NVSDK_NGX_LOGGING_LEVEL_OFF;
    setup->discoveryInfo.SDKVersion = NVSDK_NGX_Version_API;
    setup->discoveryInfo.FeatureID = NVSDK_NGX_Feature_SuperSampling;
    setup->discoveryInfo.Identifier.IdentifierType = NVSDK_NGX_Application_Identifier_Type_Project_Id;
    setup->discoveryInfo.Identifier.v.ProjectDesc.ProjectId = PROJECT_ID;
    setup->discoveryInfo.Identifier.v.ProjectDesc.EngineType = NVSDK_NGX_ENGINE_TYPE_CUSTOM;
    setup->discoveryInfo.Identifier.v.ProjectDesc.EngineVersion = setup->engineVersion.c_str();
    setup->discoveryInfo.ApplicationDataPath = setup->dataDirectory.c_str();
    setup->discoveryInfo.FeatureInfo = &setup->commonInfo;
    currentSetup = std::move(setup);
    return currentSetup.get();
}

bool hasVulkan(const RwnPluginVulkan* vulkan, bool needDevice, Error& error) {
    if (!vulkan || !vulkan->instance || !vulkan->physicalDevice || (needDevice && !vulkan->device)) {
        error.set("DLSS needs a Vulkan instance, physical device and device");
        return false;
    }
    return true;
}

bool acquireNgx(const Setup& setup, const RwnPluginVulkan& vulkan, Error& error) {
    for (DeviceEntry& entry : devices) {
        if (entry.device == vulkan.device) {
            entry.references++;
            return true;
        }
    }
    NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_Init_with_ProjectID(
        PROJECT_ID, NVSDK_NGX_ENGINE_TYPE_CUSTOM, setup.engineVersion.c_str(), setup.dataDirectory.c_str(),
        vulkan.instance, vulkan.physicalDevice, vulkan.device,
        vulkan.getInstanceProcAddr, vulkan.getDeviceProcAddr,
        &setup.commonInfo, NVSDK_NGX_Version_API);
    if (NVSDK_NGX_FAILED(result)) {
        if (result == NVSDK_NGX_Result_FAIL_FeatureNotSupported) {
            error.set("DLSS is not supported on this system");
        } else {
            error.ngx("Starting NVIDIA NGX", result);
        }
        return false;
    }
    devices.push_back(DeviceEntry{vulkan.device, 1});
    return true;
}

void releaseNgx(VkDevice device) {
    for (auto it = devices.begin(); it != devices.end(); ++it) {
        if (it->device == device) {
            if (--it->references == 0) {
                NVSDK_NGX_VULKAN_Shutdown1(device);
                devices.erase(it);
            }
            return;
        }
    }
}

class CapabilityParameters {
public:
    NVSDK_NGX_Result acquire() {
        return NVSDK_NGX_VULKAN_GetCapabilityParameters(&parameters);
    }

    ~CapabilityParameters() {
        if (parameters) {
            NVSDK_NGX_VULKAN_DestroyParameters(parameters);
        }
    }

    NVSDK_NGX_Parameter* parameters = nullptr;
};

bool checkCapabilities(NVSDK_NGX_Parameter* parameters, Error& error) {
    int needsUpdatedDriver = 0;
    if (NVSDK_NGX_SUCCEED(NVSDK_NGX_Parameter_GetI(parameters, NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver, &needsUpdatedDriver)) && needsUpdatedDriver) {
        unsigned int major = 0;
        unsigned int minor = 0;
        if (NVSDK_NGX_SUCCEED(NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMajor, &major))
            && NVSDK_NGX_SUCCEED(NVSDK_NGX_Parameter_GetUI(parameters, NVSDK_NGX_Parameter_SuperSampling_MinDriverVersionMinor, &minor))) {
            error.set("DLSS needs NVIDIA driver %u.%u or newer", major, minor);
        } else {
            error.set("DLSS needs a newer NVIDIA driver");
        }
        return false;
    }
    int available = 0;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_Parameter_GetI(parameters, NVSDK_NGX_Parameter_SuperSampling_Available, &available)) || !available) {
        error.set("DLSS is not available on this GPU");
        return false;
    }
    int initResult = 0;
    if (NVSDK_NGX_FAILED(NVSDK_NGX_Parameter_GetI(parameters, NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, &initResult)) || !initResult) {
        error.set("DLSS could not start. Check that nvngx_dlss.dll is in the runtime folder");
        return false;
    }
    return true;
}

void copyExtensions(uint32_t count, const VkExtensionProperties* properties, std::vector<std::string>& names, std::vector<const char*>& pointers, RwnPluginExtensionList& out) {
    names.clear();
    pointers.clear();
    for (uint32_t i = 0; i < count; i++) {
        names.emplace_back(properties[i].extensionName);
    }
    for (const std::string& name : names) {
        pointers.push_back(name.c_str());
    }
    out.count = static_cast<uint32_t>(pointers.size());
    out.names = pointers.empty() ? nullptr : pointers.data();
}

struct QualityMode {
    NVSDK_NGX_PerfQuality_Value value;
    const char* presetParameter;
};

constexpr QualityMode QUALITY_MODES[] = {
    {NVSDK_NGX_PerfQuality_Value_MaxPerf, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance},
    {NVSDK_NGX_PerfQuality_Value_Balanced, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced},
    {NVSDK_NGX_PerfQuality_Value_MaxQuality, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality},
    {NVSDK_NGX_PerfQuality_Value_UltraPerformance, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance},
    {NVSDK_NGX_PerfQuality_Value_UltraQuality, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraQuality},
    {NVSDK_NGX_PerfQuality_Value_DLAA, NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA},
};

uint32_t distance(uint32_t a, uint32_t b) {
    return a > b ? a - b : b - a;
}

// Per-mode ranges leave gaps, but DLSS takes any size in the overall range, so a size in a gap uses
// the mode with the closest optimal size and the overall range.
bool chooseQuality(NVSDK_NGX_Parameter* capabilities, RwnPluginContext& context, Error& error) {
    bool found = false;
    bool contained = false;
    uint32_t bestDistance = 0;
    uint32_t lowestWidth = UINT32_MAX;
    uint32_t lowestHeight = UINT32_MAX;
    uint32_t highestWidth = 0;
    uint32_t highestHeight = 0;
    for (const QualityMode& mode : QUALITY_MODES) {
        unsigned int optimalWidth = 0;
        unsigned int optimalHeight = 0;
        unsigned int maxWidth = 0;
        unsigned int maxHeight = 0;
        unsigned int minWidth = 0;
        unsigned int minHeight = 0;
        float sharpness = 0.0f;
        NVSDK_NGX_Result result = NGX_DLSS_GET_OPTIMAL_SETTINGS(capabilities, context.displayWidth, context.displayHeight, mode.value,
            &optimalWidth, &optimalHeight, &maxWidth, &maxHeight, &minWidth, &minHeight, &sharpness);
        if (NVSDK_NGX_FAILED(result) || optimalWidth == 0 || optimalHeight == 0) {
            continue;
        }
        if (maxWidth == 0 || maxHeight == 0) {
            minWidth = maxWidth = optimalWidth;
            minHeight = maxHeight = optimalHeight;
        }
        lowestWidth = minWidth < lowestWidth ? minWidth : lowestWidth;
        lowestHeight = minHeight < lowestHeight ? minHeight : lowestHeight;
        highestWidth = maxWidth > highestWidth ? maxWidth : highestWidth;
        highestHeight = maxHeight > highestHeight ? maxHeight : highestHeight;
        bool inside = context.maxRenderWidth >= minWidth && context.maxRenderWidth <= maxWidth &&
            context.maxRenderHeight >= minHeight && context.maxRenderHeight <= maxHeight;
        if (contained && !inside) {
            continue;
        }
        uint32_t modeDistance = distance(optimalWidth, context.maxRenderWidth) + distance(optimalHeight, context.maxRenderHeight);
        if (!found || (inside && !contained) || modeDistance < bestDistance) {
            found = true;
            contained = inside;
            bestDistance = modeDistance;
            context.quality = mode.value;
            context.minRenderWidth = minWidth;
            context.minRenderHeight = minHeight;
            context.maxDynamicWidth = maxWidth;
            context.maxDynamicHeight = maxHeight;
        }
    }
    bool withinAll = found && context.maxRenderWidth >= lowestWidth && context.maxRenderWidth <= highestWidth &&
        context.maxRenderHeight >= lowestHeight && context.maxRenderHeight <= highestHeight;
    if (found && !contained && withinAll) {
        context.minRenderWidth = lowestWidth;
        context.minRenderHeight = lowestHeight;
        context.maxDynamicWidth = highestWidth;
        context.maxDynamicHeight = highestHeight;
    }
    if (!contained && !withinAll) {
        if (highestWidth == 0) {
            error.set("DLSS has no quality mode for a %ux%u output", context.displayWidth, context.displayHeight);
        } else {
            error.set("DLSS can't upscale %ux%u to %ux%u. Use a render width between %u and %u",
                context.maxRenderWidth, context.maxRenderHeight, context.displayWidth, context.displayHeight, lowestWidth, highestWidth);
        }
        return false;
    }
    return true;
}

bool isDepthStencil(VkFormat format) {
    return format == VK_FORMAT_D16_UNORM_S8_UINT || format == VK_FORMAT_D24_UNORM_S8_UINT || format == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

VkImageSubresourceRange range(VkImageAspectFlags aspect) {
    return VkImageSubresourceRange{aspect, 0, 1, 0, 1};
}

void recordBarriers(const RwnPluginContext& context, VkCommandBuffer commandBuffer, const RwnPluginImage* images, const RwnPluginImage& reactiveMask, bool before) {
    VkImageMemoryBarrier barriers[RWN_PLUGIN_IMAGE_COUNT + 1] = {};
    uint32_t count = 0;
    for (int i = 0; i <= RWN_PLUGIN_IMAGE_COUNT; i++) {
        const bool isMask = i == RWN_PLUGIN_IMAGE_COUNT;
        const RwnPluginImage& image = isMask ? reactiveMask : images[i];
        if (isMask && !image.image) {
            continue;
        }
        bool output = i == RWN_PLUGIN_IMAGE_OUTPUT;
        VkImageLayout working = output ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkImageMemoryBarrier& barrier = barriers[count++];
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = image.image;
        VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
        if (i == RWN_PLUGIN_IMAGE_DEPTH) {
            aspect = isDepthStencil(image.format) ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT : VK_IMAGE_ASPECT_DEPTH_BIT;
        }
        barrier.subresourceRange = range(aspect);
        VkAccessFlags shaderAccess = output ? VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT : VK_ACCESS_SHADER_READ_BIT;
        VkAccessFlags anyAccess = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        if (before) {
            barrier.oldLayout = image.layout;
            barrier.newLayout = working;
            barrier.srcAccessMask = anyAccess;
            barrier.dstAccessMask = shaderAccess;
        } else {
            barrier.oldLayout = working;
            barrier.newLayout = image.layout;
            barrier.srcAccessMask = shaderAccess;
            barrier.dstAccessMask = anyAccess;
        }
    }
    context.cmdPipelineBarrier(commandBuffer,
        before ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        before ? VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT : VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
        0, 0, nullptr, 0, nullptr, count, barriers);
}

NVSDK_NGX_Resource_VK resource(const RwnPluginImage& image, VkImageAspectFlags aspect, bool readWrite) {
    return NVSDK_NGX_Create_ImageView_Resource_VK(image.view, image.image, range(aspect), image.format, image.width, image.height, readWrite);
}

void destroyContext(RwnPluginContext* context) {
    if (context->feature) {
        NVSDK_NGX_VULKAN_ReleaseFeature(context->feature);
    }
    if (context->parameters) {
        NVSDK_NGX_VULKAN_DestroyParameters(context->parameters);
    }
    releaseNgx(context->vulkan.device);
    delete context;
}

int32_t evaluate(RwnPluginContext& context, const RwnPluginEvaluateDesc& desc, Error& error) {
    const RwnPluginImage* images = desc.images;
    for (int i = 0; i < RWN_PLUGIN_IMAGE_COUNT; i++) {
        if (!images[i].image || !images[i].view) {
            error.set("DLSS is missing an input image");
            return RWN_PLUGIN_RESULT_INVALID_ARGUMENT;
        }
    }
    if (desc.reactiveMask.image && !desc.reactiveMask.view) {
        error.set("DLSS got a reactive mask without a view");
        return RWN_PLUGIN_RESULT_INVALID_ARGUMENT;
    }
    if (!desc.commandBuffer) {
        error.set("DLSS needs a command buffer");
        return RWN_PLUGIN_RESULT_INVALID_ARGUMENT;
    }
    const RwnPluginImage& color = images[RWN_PLUGIN_IMAGE_COLOR];
    const RwnPluginImage& output = images[RWN_PLUGIN_IMAGE_OUTPUT];
    if (output.width != context.displayWidth || output.height != context.displayHeight) {
        error.set("DLSS output is %ux%u but the context was made for %ux%u", output.width, output.height, context.displayWidth, context.displayHeight);
        return RWN_PLUGIN_RESULT_INVALID_ARGUMENT;
    }
    if (color.width < context.minRenderWidth || color.width > context.maxDynamicWidth || color.height < context.minRenderHeight || color.height > context.maxDynamicHeight) {
        error.set("DLSS can't take a %ux%u input here. It must be between %ux%u and %ux%u",
            color.width, color.height, context.minRenderWidth, context.minRenderHeight, context.maxDynamicWidth, context.maxDynamicHeight);
        return RWN_PLUGIN_RESULT_INVALID_ARGUMENT;
    }

    recordBarriers(context, desc.commandBuffer, images, desc.reactiveMask, true);

    if (!context.feature) {
        NVSDK_NGX_DLSS_Create_Params createParams{};
        createParams.Feature.InWidth = context.maxRenderWidth;
        createParams.Feature.InHeight = context.maxRenderHeight;
        createParams.Feature.InTargetWidth = context.displayWidth;
        createParams.Feature.InTargetHeight = context.displayHeight;
        createParams.Feature.InPerfQualityValue = context.quality;
        createParams.InFeatureCreateFlags = context.featureFlags;
        createParams.InEnableOutputSubrects = false;
        NVSDK_NGX_Result result = NGX_VULKAN_CREATE_DLSS_EXT1(context.vulkan.device, desc.commandBuffer, 1, 1, &context.feature, context.parameters, &createParams);
        if (NVSDK_NGX_FAILED(result)) {
            context.feature = nullptr;
            recordBarriers(context, desc.commandBuffer, images, desc.reactiveMask, false);
            error.ngx("Creating the DLSS feature", result);
            return RWN_PLUGIN_RESULT_PROVIDER_ERROR;
        }
    }

    NVSDK_NGX_Resource_VK colorResource = resource(color, VK_IMAGE_ASPECT_COLOR_BIT, false);
    NVSDK_NGX_Resource_VK depthResource = resource(images[RWN_PLUGIN_IMAGE_DEPTH], VK_IMAGE_ASPECT_DEPTH_BIT, false);
    NVSDK_NGX_Resource_VK motionResource = resource(images[RWN_PLUGIN_IMAGE_MOTION], VK_IMAGE_ASPECT_COLOR_BIT, false);
    NVSDK_NGX_Resource_VK outputResource = resource(output, VK_IMAGE_ASPECT_COLOR_BIT, true);
    NVSDK_NGX_Resource_VK biasResource{};
    if (desc.reactiveMask.image) {
        biasResource = resource(desc.reactiveMask, VK_IMAGE_ASPECT_COLOR_BIT, false);
    }

    NVSDK_NGX_VK_DLSS_Eval_Params evalParams{};
    evalParams.Feature.pInColor = &colorResource;
    evalParams.Feature.pInOutput = &outputResource;
    evalParams.Feature.InSharpness = 0.0f;
    evalParams.pInDepth = &depthResource;
    evalParams.pInMotionVectors = &motionResource;
    evalParams.InJitterOffsetX = desc.params[RWN_PLUGIN_PARAM_JITTER_X];
    evalParams.InJitterOffsetY = desc.params[RWN_PLUGIN_PARAM_JITTER_Y];
    evalParams.InRenderSubrectDimensions = NVSDK_NGX_Dimensions{color.width, color.height};
    evalParams.InReset = desc.reset ? 1 : 0;
    evalParams.InMVScaleX = -1.0f;
    evalParams.InMVScaleY = -1.0f;
    evalParams.pInBiasCurrentColorMask = desc.reactiveMask.image ? &biasResource : nullptr;

    NVSDK_NGX_Result result = NGX_VULKAN_EVALUATE_DLSS_EXT(desc.commandBuffer, context.feature, context.parameters, &evalParams);
    recordBarriers(context, desc.commandBuffer, images, desc.reactiveMask, false);
    if (NVSDK_NGX_FAILED(result)) {
        error.ngx("Running DLSS", result);
        return RWN_PLUGIN_RESULT_PROVIDER_ERROR;
    }
    return RWN_PLUGIN_RESULT_OK;
}

}

extern "C" {

RWN_PLUGIN_API uint32_t rwn_plugin_abi_version(void) {
    return RWN_PLUGIN_ABI_VERSION;
}

RWN_PLUGIN_API int32_t rwn_plugin_is_supported(const RwnPluginEnvironment* environment, const RwnPluginVulkan* vulkan, char* errorBuffer, size_t errorSize) {
    Error error(errorBuffer, errorSize);
    try {
        std::lock_guard<std::mutex> lock(stateMutex);
        const Setup* setup = setupFor(environment, error);
        if (!setup || !hasVulkan(vulkan, false, error)) {
            return 0;
        }
        NVSDK_NGX_FeatureRequirement requirement{};
        NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_GetFeatureRequirements(vulkan->instance, vulkan->physicalDevice, &setup->discoveryInfo, &requirement);
        if (NVSDK_NGX_FAILED(result)) {
            error.ngx("Checking DLSS support", result);
            return 0;
        }
        if (requirement.FeatureSupported != NVSDK_NGX_FeatureSupportResult_Supported) {
            if (requirement.FeatureSupported & NVSDK_NGX_FeatureSupportResult_AdapterUnsupported) {
                error.set("This GPU doesn't support DLSS");
            } else if (requirement.FeatureSupported & NVSDK_NGX_FeatureSupportResult_DriverVersionUnsupported) {
                error.set("DLSS needs a newer NVIDIA driver");
            } else if (requirement.FeatureSupported & NVSDK_NGX_FeatureSupportResult_OSVersionBelowMinimumSupported) {
                error.set("DLSS needs %s or newer", requirement.MinOSVersion);
            } else {
                error.set("DLSS is not available on this system");
            }
            return 0;
        }
        if (!vulkan->device) {
            return 1;
        }
        if (!acquireNgx(*setup, *vulkan, error)) {
            return 0;
        }
        bool supported = false;
        {
            CapabilityParameters capabilities;
            result = capabilities.acquire();
            if (NVSDK_NGX_FAILED(result)) {
                error.ngx("Reading DLSS capabilities", result);
            } else {
                supported = checkCapabilities(capabilities.parameters, error);
            }
        }
        releaseNgx(vulkan->device);
        return supported ? 1 : 0;
    } catch (...) {
        error.set("DLSS support check failed unexpectedly");
        return 0;
    }
}

RWN_PLUGIN_API int32_t rwn_plugin_instance_extensions(const RwnPluginEnvironment* environment, RwnPluginExtensionList* out, char* errorBuffer, size_t errorSize) {
    Error error(errorBuffer, errorSize);
    try {
        std::lock_guard<std::mutex> lock(stateMutex);
        const Setup* setup = setupFor(environment, error);
        if (!setup || !out) {
            return 0;
        }
        uint32_t count = 0;
        VkExtensionProperties* properties = nullptr;
        NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_GetFeatureInstanceExtensionRequirements(&setup->discoveryInfo, &count, &properties);
        if (NVSDK_NGX_FAILED(result)) {
            error.ngx("Reading the Vulkan instance extensions DLSS needs", result);
            return 0;
        }
        copyExtensions(properties ? count : 0, properties, instanceExtensionNames, instanceExtensionPointers, *out);
        return 1;
    } catch (...) {
        error.set("Reading the Vulkan instance extensions DLSS needs failed unexpectedly");
        return 0;
    }
}

RWN_PLUGIN_API int32_t rwn_plugin_device_requirements(const RwnPluginEnvironment* environment, const RwnPluginVulkan* vulkan, RwnPluginDeviceRequirements* out, char* errorBuffer, size_t errorSize) {
    Error error(errorBuffer, errorSize);
    try {
        std::lock_guard<std::mutex> lock(stateMutex);
        const Setup* setup = setupFor(environment, error);
        if (!setup || !out || !hasVulkan(vulkan, false, error)) {
            return 0;
        }
        uint32_t count = 0;
        VkExtensionProperties* properties = nullptr;
        NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_GetFeatureDeviceExtensionRequirements(vulkan->instance, vulkan->physicalDevice, &setup->discoveryInfo, &count, &properties);
        if (NVSDK_NGX_FAILED(result)) {
            error.ngx("Reading the Vulkan device extensions DLSS needs", result);
            return 0;
        }
        bufferDeviceAddressFeatures = VkPhysicalDeviceBufferDeviceAddressFeatures{};
        bufferDeviceAddressFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES;
        bufferDeviceAddressFeatures.bufferDeviceAddress = VK_TRUE;
        out->featureChain = &bufferDeviceAddressFeatures;
        copyExtensions(properties ? count : 0, properties, deviceExtensionNames, deviceExtensionPointers, out->extensions);
        return 1;
    } catch (...) {
        error.set("Reading the Vulkan device extensions DLSS needs failed unexpectedly");
        return 0;
    }
}

// The variant is an NGX render preset. CNN presets are deprecated and other letters fall back to the default.
static bool isSelectablePreset(int32_t preset) {
    switch (preset) {
    case NVSDK_NGX_DLSS_Hint_Render_Preset_Default:
    case NVSDK_NGX_DLSS_Hint_Render_Preset_J:
    case NVSDK_NGX_DLSS_Hint_Render_Preset_K:
    case NVSDK_NGX_DLSS_Hint_Render_Preset_L:
    case NVSDK_NGX_DLSS_Hint_Render_Preset_M:
        return true;
    default:
        return false;
    }
}

RWN_PLUGIN_API RwnPluginContext* rwn_plugin_create_context(const RwnPluginEnvironment* environment, const RwnPluginContextDesc* desc, char* errorBuffer, size_t errorSize) {
    Error error(errorBuffer, errorSize);
    try {
        std::lock_guard<std::mutex> lock(stateMutex);
        const Setup* setup = setupFor(environment, error);
        if (!setup) {
            return nullptr;
        }
        if (!desc || !hasVulkan(&desc->vulkan, true, error)) {
            return nullptr;
        }
        if (desc->maxRenderWidth == 0 || desc->maxRenderHeight == 0 || desc->displayWidth == 0 || desc->displayHeight == 0) {
            error.set("DLSS needs a render and display size");
            return nullptr;
        }
        if (!isSelectablePreset(desc->variant)) {
            error.set("DLSS doesn't offer that preset");
            return nullptr;
        }
        PFN_vkGetDeviceProcAddr getDeviceProcAddr = desc->vulkan.getDeviceProcAddr;
        if (!getDeviceProcAddr && desc->vulkan.getInstanceProcAddr) {
            getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(desc->vulkan.getInstanceProcAddr(desc->vulkan.instance, "vkGetDeviceProcAddr"));
        }
        PFN_vkCmdPipelineBarrier cmdPipelineBarrier = getDeviceProcAddr
            ? reinterpret_cast<PFN_vkCmdPipelineBarrier>(getDeviceProcAddr(desc->vulkan.device, "vkCmdPipelineBarrier"))
            : nullptr;
        if (!cmdPipelineBarrier) {
            error.set("DLSS could not load vkCmdPipelineBarrier");
            return nullptr;
        }

        if (!acquireNgx(*setup, desc->vulkan, error)) {
            return nullptr;
        }
        auto context = std::make_unique<RwnPluginContext>();
        context->vulkan = desc->vulkan;
        context->maxRenderWidth = desc->maxRenderWidth;
        context->maxRenderHeight = desc->maxRenderHeight;
        context->displayWidth = desc->displayWidth;
        context->displayHeight = desc->displayHeight;
        context->cmdPipelineBarrier = cmdPipelineBarrier;
        context->featureFlags = NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
        if (desc->flags & RWN_PLUGIN_FLAG_HDR) {
            context->featureFlags |= NVSDK_NGX_DLSS_Feature_Flags_IsHDR;
        }
        if (desc->flags & RWN_PLUGIN_FLAG_DEPTH_INVERTED) {
            context->featureFlags |= NVSDK_NGX_DLSS_Feature_Flags_DepthInverted;
        }
        if (desc->flags & RWN_PLUGIN_FLAG_AUTO_EXPOSURE) {
            context->featureFlags |= NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
        }

        bool ready = false;
        {
            CapabilityParameters capabilities;
            NVSDK_NGX_Result result = capabilities.acquire();
            if (NVSDK_NGX_FAILED(result)) {
                error.ngx("Reading DLSS capabilities", result);
            } else {
                ready = checkCapabilities(capabilities.parameters, error) && chooseQuality(capabilities.parameters, *context, error);
            }
        }
        if (ready) {
            NVSDK_NGX_Result result = NVSDK_NGX_VULKAN_AllocateParameters(&context->parameters);
            if (NVSDK_NGX_FAILED(result)) {
                context->parameters = nullptr;
                error.ngx("Allocating DLSS parameters", result);
                ready = false;
            }
        }
        if (!ready) {
            destroyContext(context.release());
            return nullptr;
        }
        for (const QualityMode& mode : QUALITY_MODES) {
            NVSDK_NGX_Parameter_SetUI(context->parameters, mode.presetParameter, static_cast<unsigned int>(desc->variant));
        }
        return context.release();
    } catch (...) {
        error.set("Creating the DLSS context failed unexpectedly");
        return nullptr;
    }
}

RWN_PLUGIN_API int32_t rwn_plugin_evaluate(RwnPluginContext* context, const RwnPluginEvaluateDesc* desc, char* errorBuffer, size_t errorSize) {
    Error error(errorBuffer, errorSize);
    if (!context) {
        error.set("The DLSS context is not valid");
        return RWN_PLUGIN_RESULT_INVALID_CONTEXT;
    }
    if (!desc) {
        error.set("DLSS got no frame description");
        return RWN_PLUGIN_RESULT_INVALID_ARGUMENT;
    }
    // No stateMutex: create, evaluate and destroy for a context all run on the render thread, and evaluate reads no shared state.
    try {
        return evaluate(*context, *desc, error);
    } catch (...) {
        error.set("DLSS failed unexpectedly");
        return RWN_PLUGIN_RESULT_PROVIDER_ERROR;
    }
}

RWN_PLUGIN_API void rwn_plugin_destroy_context(RwnPluginContext* context) {
    if (!context) {
        return;
    }
    try {
        std::lock_guard<std::mutex> lock(stateMutex);
        destroyContext(context);
    } catch (...) {
        // Exceptions must not cross the C ABI, and destroy has no way to report one.
    }
}

}
