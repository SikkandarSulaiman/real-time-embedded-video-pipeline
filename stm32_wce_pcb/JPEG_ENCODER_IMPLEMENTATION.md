# JPEG Encoder Implementation for RGB565 on STM32H743

## Overview
This implementation provides a complete RGB565 → JPEG encoding pipeline for your STM32H743 with hardware JPEG acceleration.

## Files Created

### 1. `jpeg_encoder.h` / `jpeg_encoder.c`
High-level JPEG encoding API that handles:
- **RGB565 → YCbCr color space conversion** (using STM32 jpeg_utils library)
- **YCbCr → MCU block organization** (for hardware JPEG encoder)
- **DMA-based JPEG encoding** via HAL_JPEG_Encode_DMA
- **Encoding completion detection** and error handling

#### Key Functions:
```c
// Initialize encoder and color tables
HAL_StatusTypeDef JPEG_Encoder_Init(void);

// Encode RGB565 buffer to JPEG
uint32_t JPEG_Encode_RGB565(JPEG_HandleTypeDef *hjpeg,
                            uint8_t *rgb565_buffer,
                            uint32_t width,
                            uint32_t height,
                            uint32_t quality,
                            uint8_t *jpeg_output_buffer,
                            uint32_t max_output_size);

// Get encoded size
uint32_t JPEG_Get_Encoded_Size(void);
```

### 2. `jpeg_utils_conf.h`
Configuration file for the STM32 JPEG utilities library:
- Enables RGB565 encoding (`JPEG_RGB_FORMAT = JPEG_RGB565`)
- Disables decoding (encoding only)
- Configured for YCbCr 4:2:0 chroma subsampling

### 3. Updated `capture_thread.c`
- Added `#include "jpeg_encoder.h"`
- Called `JPEG_Encoder_Init()` during camera initialization
- Updated MSG_STOP_STREAM handler to use `JPEG_Encode_RGB565()`

## Data Flow

```
framebuffer[0] (RGB565)
    ↓
JPEG_Encode_RGB565()
    ├→ JPEG_GetEncodeColorConvertFunc() → Get color converter
    ├→ convert_func() → RGB565 → MCU (YCbCr blocks)
    ├→ HAL_JPEG_Encode_DMA() → Hardware JPEG encoding
    └→ jpeg_output_buffer (JPEG compressed data)
```

## Memory Layout

**Input:** 
- RGB565 buffer: 320 × 240 × 2 = 153,600 bytes ✓ (fits in your framebuffer)

**Intermediate:**
- MCU conversion buffer: ~57,600 bytes (38% of RGB565 due to 4:2:0 chroma subsampling)

**Output:**
- JPEG buffer: Up to 128 KB ✓ (your existing buffer)

## Usage Example

```c
// During capture thread initialization
JPEG_Encoder_Init();

// When you have an RGB565 frame in framebuffer[0]
uint32_t jpeg_size = JPEG_Encode_RGB565(&hjpeg,
                                        (uint8_t *)framebuffer[0],
                                        IMG_WIDTH,      // 320
                                        IMG_HEIGHT,     // 240
                                        JPEG_QUALITY,   // 75
                                        jpeg_output_buffer,
                                        JPEG_OUTPUT_SIZE);

if (jpeg_size > 0) {
    uprintf("JPEG encoded successfully: %lu bytes\r\n", jpeg_size);
    // jpeg_output_buffer now contains your JPEG data
} else {
    uprintf("JPEG encoding failed\r\n");
}
```

## Configuration in CubeMX

Ensure these MDMA settings (already provided):
- **MDMA Request:** JPEG input FIFO not full
- **Buffer Transfer Length:** 4 (word-aligned)
- **Data Width (Source):** Word (32-bit)
- **Data Width (Destination):** Word (32-bit)
- **Increment Mode (Source):** Increment by word
- **Increment Mode (Destination):** Fixed
- **Burst Size:** Enabled
- **Priority:** High

JPEG Peripheral Settings:
- ✓ JPEG enabled
- ✓ JPEG_RGB_FORMAT = JPEG_RGB565
- ✓ USE_JPEG_DECODER = 0 (encoding only)

## Encoding Parameters

| Parameter | Value | Notes |
|-----------|-------|-------|
| **Color Space** | YCbCr | Required for JPEG |
| **Chroma Subsampling** | 4:2:0 | Best compression/quality ratio |
| **Quality** | 75 | Adjustable (1-100) |
| **DCT Method** | ISLOW | Standard DCT |
| **Timeout** | 5 seconds | Prevents infinite hang |

## Notes

1. **Blocking Operation:** `JPEG_Encode_RGB565()` blocks until encoding completes (with 5-second timeout)
2. **Thread-Safe:** Use proper locking if calling from multiple FreeRTOS tasks
3. **Color Format:** Input must be RGB565 (5-bit R, 6-bit G, 5-bit B)
4. **Output Location:** Encoded JPEG is written to `jpeg_output_buffer`
5. **Error Handling:** Returns 0 on failure, check logs for details

## Debugging

Enable debug output in `capture_thread.c` for encoding progress:
- MCU count
- Conversion size
- Encoding completion
- Any errors

All messages use the existing `uprintf()` function for serial logging.
