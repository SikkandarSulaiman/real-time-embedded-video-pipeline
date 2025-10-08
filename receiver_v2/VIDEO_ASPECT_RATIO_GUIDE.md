# Video Box Aspect Ratio Configuration Guide

## Overview
Your modular application uses `AspectRatioLabel` component which supports both **automatic image aspect ratio preservation** and **fixed container aspect ratios**.

## Current Behavior
- **Image Aspect Ratio**: Automatically preserved (images scale proportionally)
- **Container Aspect Ratio**: Currently follows the minimum size (320x240 = 4:3)

## Methods to Set Aspect Ratio

### Method 1: Fixed Container Aspect Ratio

#### In Code (Recommended)
```python
# In main_window.py, after creating video_label:

# 16:9 Widescreen (most common for modern displays)
self.video_label.set_fixed_aspect_ratio(16/9)  # 1.78

# 4:3 Standard (matches RGB565 320x240 format)  
self.video_label.set_fixed_aspect_ratio(4/3)   # 1.33

# Square format
self.video_label.set_fixed_aspect_ratio(1.0)   # 1.0

# Custom ratio
self.video_label.set_fixed_aspect_ratio(2.0)   # 2:1 ultra-wide
```

#### Using Presets
```python
# Use convenient preset names
self.set_video_aspect_ratio_preset('16:9')    # Widescreen
self.set_video_aspect_ratio_preset('4:3')     # Standard TV
self.set_video_aspect_ratio_preset('square')  # Square
self.set_video_aspect_ratio_preset('rgb565')  # Current camera format
```

### Method 2: Dynamic Runtime Changes

#### Add UI Controls
You can add buttons or menu items to change aspect ratio dynamically:

```python
# Add to your UI creation code:
aspect_ratio_buttons = QHBoxLayout()

btn_16_9 = QPushButton("16:9")
btn_16_9.clicked.connect(lambda: self.set_video_aspect_ratio_preset('16:9'))

btn_4_3 = QPushButton("4:3") 
btn_4_3.clicked.connect(lambda: self.set_video_aspect_ratio_preset('4:3'))

btn_square = QPushButton("Square")
btn_square.clicked.connect(lambda: self.set_video_aspect_ratio_preset('square'))

aspect_ratio_buttons.addWidget(QLabel("Aspect:"))
aspect_ratio_buttons.addWidget(btn_16_9)
aspect_ratio_buttons.addWidget(btn_4_3)
aspect_ratio_buttons.addWidget(btn_square)

# Add this layout to your UI
```

### Method 3: Configuration-Based

#### Add to config.py
```python
# Video display configuration
VIDEO_ASPECT_RATIO = 16/9  # Default aspect ratio
VIDEO_MIN_WIDTH = 320
VIDEO_MIN_HEIGHT = 240
```

#### Use in main_window.py
```python
from ..config import VIDEO_ASPECT_RATIO

# In __init__ method:
self.video_label.set_fixed_aspect_ratio(VIDEO_ASPECT_RATIO)
```

## Common Aspect Ratios

| Ratio | Decimal | Description | Use Case |
|-------|---------|-------------|----------|
| 16:9  | 1.78    | Widescreen | Modern displays, HD video |
| 4:3   | 1.33    | Standard   | Old TV, RGB565 camera |
| 3:2   | 1.50    | Photo      | Digital cameras |
| 21:9  | 2.33    | Ultra-wide | Cinema, gaming |
| 1:1   | 1.00    | Square     | Social media, thumbnails |

## Example Implementation

Here's how to add aspect ratio controls to your UI:

```python
def _create_video_controls(self, parent_layout):
    """Create video display controls including aspect ratio."""
    video_controls = QGroupBox("Video Display")
    layout = QGridLayout(video_controls)
    
    # Aspect ratio controls
    layout.addWidget(QLabel("Aspect Ratio:"), 0, 0)
    
    btn_16_9 = QPushButton("16:9")
    btn_4_3 = QPushButton("4:3") 
    btn_square = QPushButton("Square")
    btn_auto = QPushButton("Auto")
    
    btn_16_9.clicked.connect(lambda: self.set_video_aspect_ratio(16/9))
    btn_4_3.clicked.connect(lambda: self.set_video_aspect_ratio(4/3))
    btn_square.clicked.connect(lambda: self.set_video_aspect_ratio(1.0))
    btn_auto.clicked.connect(lambda: self.video_label.set_fixed_aspect_ratio(None))
    
    layout.addWidget(btn_16_9, 0, 1)
    layout.addWidget(btn_4_3, 0, 2)
    layout.addWidget(btn_square, 0, 3)
    layout.addWidget(btn_auto, 0, 4)
    
    parent_layout.addWidget(video_controls)
```

## Quick Setup for Common Scenarios

### For RGB565 Camera (320x240)
```python
# Matches your current camera format
self.video_label.set_fixed_aspect_ratio(4/3)
```

### For Modern Widescreen Display
```python
# Better for modern monitors
self.video_label.set_fixed_aspect_ratio(16/9)
```

### For Automatic (Current Behavior)
```python
# No fixed ratio - adapts to image
# This is the current default behavior
```

## Testing Your Changes

1. **Run the modular version**: `python main_modular.py`
2. **Check the video display** - it should maintain the aspect ratio you set
3. **Resize the window** - the video box should maintain proportions
4. **Load an image** - it should scale properly within the container

## Advanced Customization

For more control, you can modify the `AspectRatioLabel` component:

```python
# In components.py, add scaling modes:
def set_scaling_mode(self, mode):
    """Set how images scale within the container."""
    # Qt.KeepAspectRatio - maintains image aspect ratio (current)
    # Qt.IgnoreAspectRatio - stretches to fill container
    # Qt.KeepAspectRatioByExpanding - crops to fill container
    self._scaling_mode = mode
```

This gives you complete control over how your video/image display behaves!