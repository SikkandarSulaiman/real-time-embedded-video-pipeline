#!/usr/bin/env python3
"""
Test script for the modular WiFi-BLE Video Transfer application.
Verifies that all modules can be imported and basic functionality works.
"""

import sys
import os
import numpy as np

# Add modules to path
sys.path.insert(0, os.path.join(os.path.dirname(__file__), 'modules'))

def test_imports():
    """Test that all modules can be imported."""
    print("Testing module imports...")
    
    try:
        # Test config module
        from modules.config import image_config, set_rgb565_dimensions
        print("✓ Config module imported successfully")
        
        # Test core modules
        from modules.core.image_processing import ImageProcessor
        from modules.core.pid_controller import SimplePID
        print("✓ Core modules imported successfully")
        
        # Test communication modules
        from modules.communication.udp_client import SocketClient
        from modules.communication.ble_client import BLEWorker, BLE_AVAILABLE
        from modules.communication.camera_protocol import CameraDataProcessor, ArducamMegaCameraDataProcess
        print("✓ Communication modules imported successfully")
        
        # Test services
        from modules.services.logging_service import LoggingService, get_logger
        print("✓ Services imported successfully")
        
        # Test UI modules (might fail if PyQt5 not available)
        try:
            from modules.ui.components import AspectRatioLabel
            from modules.ui.main_window import WifiCamHostGUI
            print("✓ UI modules imported successfully")
        except ImportError as e:
            print(f"⚠ UI modules import failed (PyQt5 not available?): {e}")
        
        return True
        
    except ImportError as e:
        print(f"✗ Import failed: {e}")
        return False

def test_image_processing():
    """Test image processing functionality."""
    print("\nTesting image processing...")
    
    try:
        from modules.core.image_processing import ImageProcessor
        from modules.config import image_config
        
        # Test configuration
        original_dims = image_config.dimensions
        image_config.set_dimensions(320, 240)
        assert image_config.dimensions == (320, 240)
        assert image_config.expected_rgb565_size == 153600
        print("✓ Configuration management works")
        
        # Test RGB565 validation
        valid_data = b'\x00' * 153600  # 320x240 RGB565 data
        invalid_data = b'\x00' * 1000
        
        assert ImageProcessor.is_valid_rgb565_size(valid_data)
        assert not ImageProcessor.is_valid_rgb565_size(invalid_data)
        print("✓ RGB565 size validation works")
        
        # Test RGB565 to RGB888 conversion
        rgb888 = ImageProcessor.rgb565_to_rgb888(valid_data)
        assert rgb888.shape == (240, 320, 3)
        assert rgb888.dtype == np.uint8
        print("✓ RGB565 to RGB888 conversion works")
        
        # Test JPEG marker detection
        jpeg_data = b'\xFF\xD8' + b'\x00' * 100 + b'\xFF\xD9'
        non_jpeg_data = b'\x00' * 104
        
        assert ImageProcessor.has_jpeg_markers(jpeg_data)
        assert not ImageProcessor.has_jpeg_markers(non_jpeg_data)
        print("✓ JPEG marker detection works")
        
        # Restore original dimensions
        image_config.set_dimensions(*original_dims)
        
        return True
        
    except Exception as e:
        print(f"✗ Image processing test failed: {e}")
        return False

def test_pid_controller():
    """Test PID controller functionality."""
    print("\nTesting PID controller...")
    
    try:
        from modules.core.pid_controller import SimplePID
        
        # Create PID controller
        pid = SimplePID(kp=1.0, ki=0.1, kd=0.01)
        
        # Test step response
        error = 10.0
        dt = 0.1
        output = pid.step(error, dt)
        
        assert isinstance(output, float)
        assert output != 0  # Should produce some output for non-zero error
        print("✓ PID step calculation works")
        
        # Test reset
        pid.reset()
        state = pid.get_state()
        assert state['integral'] == 0.0
        assert state['prev_error'] == 0.0
        print("✓ PID reset works")
        
        return True
        
    except Exception as e:
        print(f"✗ PID controller test failed: {e}")
        return False

def test_logging_service():
    """Test logging service functionality."""
    print("\nTesting logging service...")
    
    try:
        from modules.services.logging_service import LoggingService, get_logger
        
        # Test logger creation
        logger = LoggingService(enable_console=False)  # Disable console for test
        
        # Test logging methods
        logger.info("Test info message")
        logger.warning("Test warning message")
        logger.error("Test error message")
        logger.debug("Test debug message")
        print("✓ Logging methods work")
        
        # Test global logger
        global_logger = get_logger()
        assert isinstance(global_logger, LoggingService)
        print("✓ Global logger works")
        
        return True
        
    except Exception as e:
        print(f"✗ Logging service test failed: {e}")
        return False

def test_camera_protocol():
    """Test camera protocol functionality."""
    print("\nTesting camera protocol...")
    
    try:
        from modules.communication.camera_protocol import CameraDataProcessor, ArducamMegaCameraDataProcess
        from modules.config import image_config
        
        # Test processor creation
        processor = CameraDataProcessor()
        assert processor is not None
        print("✓ Camera processor creation works")
        
        # Test backward compatibility alias
        legacy_processor = ArducamMegaCameraDataProcess()
        assert legacy_processor is not None
        print("✓ Legacy alias works")
        
        # Test invalid command processing
        invalid_cmd = b"invalid"
        result = processor.process_command(invalid_cmd)
        assert "Invalid" in result
        print("✓ Invalid command handling works")
        
        # Test RGB565 frame processing (mock data)
        width, height = image_config.dimensions
        rgb565_size = width * height * 2
        
        # Create a mock RGB565 frame: FF AA | 01 | size(4LE) | rgb565_data | FF BB
        frame_type = 0x01
        size_bytes = rgb565_size.to_bytes(4, 'little')
        rgb565_data = b'\x00' * rgb565_size  # Mock RGB565 data
        
        valid_frame = b'\xFF\xAA' + bytes([frame_type]) + size_bytes + rgb565_data + b'\xFF\xBB'
        
        result = processor.process_command(valid_frame)
        assert "RGB565 FrameSize" in result
        print("✓ RGB565 frame processing works")
        
        # Test statistics
        stats = processor.get_statistics()
        assert isinstance(stats, dict)
        assert 'bytes_accumulated' in stats
        print("✓ Statistics reporting works")
        
        return True
        
    except Exception as e:
        print(f"✗ Camera protocol test failed: {e}")
        return False


def test_configuration():
    """Test configuration management."""
    print("\nTesting configuration...")
    
    try:
        from modules.config import image_config, ImageConfig
        
        # Test ImageConfig class
        config = ImageConfig(640, 480)
        assert config.dimensions == (640, 480)
        assert config.expected_rgb565_size == 614400
        
        # Test validation
        assert config.validate_rgb565_size(614400)
        assert not config.validate_rgb565_size(1000)
        
        print("✓ Configuration class works")
        
        # Test global config
        original_dims = image_config.dimensions
        image_config.set_dimensions(160, 120)
        assert image_config.dimensions == (160, 120)
        
        # Restore
        image_config.set_dimensions(*original_dims)
        print("✓ Global configuration works")
        
        return True
        
    except Exception as e:
        print(f"✗ Configuration test failed: {e}")
        return False

def main():
    """Run all tests."""
    print("=" * 60)
    print("Modular WiFi-BLE Video Transfer - Module Tests")
    print("=" * 60)
    
    tests = [
        test_imports,
        test_configuration,
        test_image_processing,
        test_pid_controller,
        test_logging_service,
        test_camera_protocol,
    ]
    
    passed = 0
    total = len(tests)
    
    for test in tests:
        try:
            if test():
                passed += 1
        except Exception as e:
            print(f"✗ Test {test.__name__} crashed: {e}")
    
    print("\n" + "=" * 60)
    print(f"Test Results: {passed}/{total} tests passed")
    
    if passed == total:
        print("🎉 All tests passed! The modular structure is working correctly.")
        return 0
    else:
        print("❌ Some tests failed. Please check the implementation.")
        return 1

if __name__ == "__main__":
    sys.exit(main())