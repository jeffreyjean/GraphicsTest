# Vulkan headers

The files in `include\vulkan` are unmodified headers from
[KhronosGroup/Vulkan-Headers v1.2.198](https://github.com/KhronosGroup/Vulkan-Headers/tree/v1.2.198).
They are distributed under the Apache 2.0 license in `LICENSE.txt`.

GraphicsTest uses Vulkan 1.0 and loads the GPU driver's Vulkan runtime dynamically.
These headers are build-time dependencies only; no Vulkan SDK or loader is bundled.
