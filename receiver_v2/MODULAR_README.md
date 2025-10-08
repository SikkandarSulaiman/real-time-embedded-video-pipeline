# Modular WiFi-BLE Video Transfer Application

This document describes the modular refactoring of the original monolithic `Final.py` file into a well-structured, maintainable application.

## Project Structure

```
modules/
├── __init__.py                 # Main modules package
├── config.py                   # Configuration and constants
├── core/                       # Core business logic
│   ├── __init__.py
│   ├── image_processing.py     # RGB565/RGB888 conversion
│   └── pid_controller.py       # PID control system
├── communication/              # Communication protocols
│   ├── __init__.py
│   ├── udp_client.py          # UDP socket communication
│   ├── ble_client.py          # BLE communication
│   └── camera_protocol.py     # Camera data processing
├── services/                   # Application services
│   ├── __init__.py
│   └── logging_service.py     # Centralized logging
└── ui/                        # User interface
    ├── __init__.py
    ├── components.py          # Reusable UI components
    └── main_window.py         # Main application window
```

## Module Breakdown

### 1. Configuration Module (`config.py`)
- **Purpose**: Centralized configuration management
- **Contains**: 
  - Global constants (RGB565 dimensions, BLE UUIDs, etc.)
  - Configuration classes (`ImageConfig`)
  - Default values for all application settings
- **Benefits**: Single source of truth for configuration

### 2. Core Modules (`core/`)

#### Image Processing (`core/image_processing.py`)
- **Purpose**: Pure image processing logic
- **Features**:
  - RGB565 to RGB888 conversion
  - Image format validation
  - JPEG marker detection
- **Dependencies**: None (pure business logic)
- **Testing**: Easy to unit test without UI dependencies

#### PID Controller (`core/pid_controller.py`)
- **Purpose**: Control system implementation
- **Features**:
  - Proportional-Integral-Derivative control
  - Windup protection
  - Configurable parameters
- **Use Case**: Transmission power control based on throughput

#### Camera Protocol (`communication/camera_protocol.py`)
- **Purpose**: Camera data protocol handling
- **Features**:
  - RGB565 and JPEG frame processing
  - Protocol frame parsing (FF AA ... FF BB)
  - Throughput statistics
  - Backward compatibility with ArducamMegaCameraDataProcess
- **Use Case**: Processing camera frames from UDP/WiFi communication

### 3. Communication Modules (`communication/`)

#### UDP Client (`communication/udp_client.py`)
- **Purpose**: UDP communication with camera devices
- **Features**:
  - Frame assembly using delimiters (FF AA ... FF BB)
  - Non-strict mode for cross-packet assembly
  - Backpressure handling
- **Threading**: Designed to run in QThread

#### BLE Client (`communication/ble_client.py`)
- **Purpose**: BLE communication with Nordic devices
- **Features**:
  - Automatic device discovery
  - Frame assembly with length validation
  - Throughput monitoring and TXP control
  - RSSI monitoring
  - Robust error handling and reconnection
- **Dependencies**: Bleak library (with graceful fallback)

### 4. Services (`services/`)

#### Logging Service (`services/logging_service.py`)
- **Purpose**: Centralized logging functionality
- **Features**:
  - File and console output
  - Automatic timestamping
  - Log level filtering
  - Thread-safe operation
  - PyQt signal integration

### 5. UI Modules (`ui/`)

#### Components (`ui/components.py`)
- **Purpose**: Reusable UI widgets
- **Contains**: `AspectRatioLabel` for maintaining image aspect ratios
- **Benefits**: Reusable across different parts of the application

#### Main Window (`ui/main_window.py`)
- **Purpose**: Main application window and UI orchestration
- **Features**:
  - Clean separation of UI and business logic
  - Event handling delegation to appropriate modules
  - Minimal business logic in UI layer

## Key Benefits of Modular Design

### 1. **Separation of Concerns**
- Each module has a single, well-defined responsibility
- UI logic separated from business logic
- Communication protocols isolated from image processing

### 2. **Testability**
- Core modules can be unit tested without PyQt dependencies
- Mock dependencies easily for isolated testing
- Clear interfaces between modules

### 3. **Maintainability**
- Changes in one module don't affect others
- Easier to locate and fix bugs
- Clear module boundaries

### 4. **Reusability**
- Core logic can be used in different applications
- UI components can be reused across windows
- Communication modules can work with different UIs

### 5. **Parallel Development**
- Multiple developers can work on different modules
- Reduced merge conflicts
- Clear API boundaries

## Usage Examples

### Running the Modular Application
```python
# Run the new modular version
python main_modular.py
```

### Using Individual Modules
```python
# Image processing
from modules.core.image_processing import ImageProcessor
processor = ImageProcessor()
rgb888 = processor.rgb565_to_rgb888(rgb565_data, 320, 240)

# Configuration
from modules.config import image_config
width, height = image_config.dimensions
image_config.set_dimensions(640, 480)

# Logging
from modules.services.logging_service import setup_logger
logger = setup_logger("app.log", enable_console=True)
logger.info("Application started")

# Camera protocol
from modules.communication.camera_protocol import CameraDataProcessor
processor = CameraDataProcessor()
result = processor.process_command(frame_data)
```

## Migration Guide

### From Original `Final.py`
1. **Global constants** → `modules/config.py`
2. **Image processing functions** → `modules/core/image_processing.py`
3. **SimplePID class** → `modules/core/pid_controller.py`
4. **SocketClient class** → `modules/communication/udp_client.py`
5. **BLEWorker class** → `modules/communication/ble_client.py`
6. **ArducamMegaCameraDataProcess class** → `modules/communication/camera_protocol.py`
7. **AspectRatioLabel class** → `modules/ui/components.py`
8. **WifiCamHostGUI class** → `modules/ui/main_window.py`

### Backward Compatibility
The modular version maintains backward compatibility by:
- Preserving original function signatures
- Providing compatibility functions where needed
- Keeping the same PyQt signal/slot interfaces

## Dependencies

### Required
- PyQt5
- numpy
- Pillow (PIL)
- configparser (built-in)

### Optional
- bleak (for BLE functionality)

## Testing

Each module can be tested independently:

```python
# Test image processing
import unittest
from modules.core.image_processing import ImageProcessor

class TestImageProcessor(unittest.TestCase):
    def test_rgb565_conversion(self):
        # Test without any PyQt dependencies
        processor = ImageProcessor()
        # ... test implementation

# Test configuration
from modules.config import ImageConfig

def test_image_config():
    config = ImageConfig(320, 240)
    assert config.expected_rgb565_size == 153600
```

## Future Enhancements

1. **Plugin Architecture**: Extend with plugin system for different camera types
2. **Configuration Files**: YAML/JSON configuration file support
3. **Network Discovery**: Automatic camera discovery
4. **Recording**: Video recording capabilities
5. **Metrics**: Performance metrics and monitoring
6. **API**: REST API for remote control

## Performance Considerations

- **Memory**: Reduced memory usage through better resource management
- **Threading**: Proper thread isolation prevents UI blocking
- **I/O**: Asynchronous operations where appropriate
- **Caching**: Smart caching of processed images and configurations

This modular architecture provides a solid foundation for future development while maintaining all the functionality of the original monolithic application.