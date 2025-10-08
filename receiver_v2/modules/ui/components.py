#!/usr/bin/env python3
"""
UI components module for WiFi-BLE Video Transfer application.
Contains reusable UI widgets and components.
"""

from typing import Optional
from PyQt5.QtCore import Qt, QSize
from PyQt5.QtGui import QPixmap, QResizeEvent
from PyQt5.QtWidgets import QLabel, QSizePolicy


class AspectRatioLabel(QLabel):
    """
    QLabel that maintains aspect ratio when displaying images.
    
    Automatically scales pixmaps to fit the widget size while preserving
    the original aspect ratio and centering the image.
    """
    
    def __init__(self, *args, **kwargs):
        """Initialize the aspect ratio label."""
        super().__init__(*args, **kwargs)
        self._orig_pm: Optional[QPixmap] = None
        self._fixed_aspect_ratio: Optional[float] = None
        self.setAlignment(Qt.AlignCenter)
        self.setSizePolicy(QSizePolicy.Expanding, QSizePolicy.Expanding)

    def set_fixed_aspect_ratio(self, ratio: float) -> None:
        """
        Set a fixed aspect ratio for the container (width/height).
        
        Args:
            ratio: Aspect ratio as width/height (e.g., 16/9 = 1.78, 4/3 = 1.33)
        """
        self._fixed_aspect_ratio = ratio
        self.update()

    def sizeHint(self):
        """Return size hint based on fixed aspect ratio if set."""
        if self._fixed_aspect_ratio is not None:
            # Return a size based on the fixed aspect ratio
            base_height = 240  # Base height
            base_width = int(base_height * self._fixed_aspect_ratio)
            return QSize(base_width, base_height)
        return super().sizeHint()

    def heightForWidth(self, width: int) -> int:
        """Return height for given width maintaining aspect ratio."""
        if self._fixed_aspect_ratio is not None:
            return int(width / self._fixed_aspect_ratio)
        return super().heightForWidth(width)

    def hasHeightForWidth(self) -> bool:
        """Return True if widget has height for width."""
        return self._fixed_aspect_ratio is not None

    def setPixmap(self, pixmap: QPixmap) -> None:  # type: ignore[override]
        """
        Set pixmap while preserving original for aspect ratio calculations.
        
        Args:
            pixmap: QPixmap to display
        """
        self._orig_pm = QPixmap(pixmap)
        self._apply_scaled()

    def resizeEvent(self, event: QResizeEvent) -> None:  # type: ignore[override]
        """Handle resize events by rescaling the pixmap."""
        super().resizeEvent(event)
        self._apply_scaled()

    def _apply_scaled(self) -> None:
        """Apply scaled pixmap that maintains aspect ratio."""
        if self._orig_pm is None or self._orig_pm.isNull():
            super().setPixmap(QPixmap())
            return
            
        # Scale pixmap to fit widget while maintaining aspect ratio
        scaled = self._orig_pm.scaled(
            self.size(), 
            Qt.KeepAspectRatio, 
            Qt.SmoothTransformation
        )
        super().setPixmap(scaled)
    
    def clear_image(self) -> None:
        """Clear the displayed image."""
        self._orig_pm = None
        super().setPixmap(QPixmap())
    
    def has_image(self) -> bool:
        """Check if an image is currently displayed."""
        return self._orig_pm is not None and not self._orig_pm.isNull()
    
    def get_original_size(self) -> tuple[int, int]:
        """Get the original pixmap size."""
        if self._orig_pm and not self._orig_pm.isNull():
            return (self._orig_pm.width(), self._orig_pm.height())
        return (0, 0)
    
    def get_scaled_size(self) -> tuple[int, int]:
        """Get the current scaled pixmap size."""
        current_pixmap = super().pixmap()
        if current_pixmap and not current_pixmap.isNull():
            return (current_pixmap.width(), current_pixmap.height())
        return (0, 0)