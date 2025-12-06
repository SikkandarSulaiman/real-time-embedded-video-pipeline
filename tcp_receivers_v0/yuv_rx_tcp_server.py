import socket
import numpy as np
import time
import cv2
import sys
from PIL import Image
import io

# ========== CONFIGURATION ==========
HOST = socket.gethostbyname(socket.gethostname())
if len(sys.argv) > 1:
    HOST = sys.argv[1]
PORT = 65432
IMAGE_WIDTH = 320
IMAGE_HEIGHT = 240
YUV_FORMAT = 'YUYV'  # YUV422 format: 'YUYV', 'UYVY', 'YVYU', 'VYUY'

# JPEG Configuration
ENABLE_JPEG = False  # Set to False to disable JPEG encoding and display
JPEG_QUALITY = 85  # JPEG quality (1-100, higher = better)

def yuv422_to_bgr888(data, format_type='YUYV'):
    """
    Convert YUV422 data to BGR888.
    
    format_type can be:
    - 'YUYV': Y U Y V interleaved (most common)
    - 'UYVY': U Y V Y interleaved
    - 'YVYU': Y V Y U interleaved
    - 'VYUY': V Y U Y interleaved
    """
    arr = np.frombuffer(data, dtype=np.uint8)

    expected = IMAGE_WIDTH * IMAGE_HEIGHT * 2
    if arr.size != expected:
        raise ValueError(f"Got {arr.size} bytes, expected {expected}")

    # Reshape to (height, width, 2) for raw bytes
    raw = arr.reshape((IMAGE_HEIGHT, IMAGE_WIDTH, 2))
    
    if format_type == 'YUYV':
        # Convert from YUYV directly
        bgr = cv2.cvtColor(raw, cv2.COLOR_YUV2BGR_YUYV)
    elif format_type == 'UYVY':
        # Convert from UYVY
        bgr = cv2.cvtColor(raw, cv2.COLOR_YUV2BGR_UYVY)
    elif format_type == 'YVYU':
        # Convert from YVYU
        bgr = cv2.cvtColor(raw, cv2.COLOR_YUV2BGR_YVYU)
    elif format_type == 'VYUY':
        # Manual conversion for VYUY (V Y U Y)
        # Rearrange to YUYV format first
        rearranged = np.zeros((IMAGE_HEIGHT, IMAGE_WIDTH * 2), dtype=np.uint8)
        rearranged[:, 0::4] = raw[:, 1::2]  # Y from odd positions
        rearranged[:, 1::4] = raw[:, 0::2]  # V from even positions
        rearranged[:, 2::4] = raw[:, 3::2]  # Y from odd+2 positions
        rearranged[:, 3::4] = raw[:, 2::2]  # U from even+1 positions
        rearranged = rearranged.reshape((IMAGE_HEIGHT, IMAGE_WIDTH, 2))
        bgr = cv2.cvtColor(rearranged, cv2.COLOR_YUV2BGR_YUYV)
    else:
        raise ValueError(f"Unknown format type: {format_type}")
    
    return bgr


def yuv422_to_yuv444(data, format_type='YUYV'):
    """
    Convert YUV422 to YUV444 (full resolution for all channels).
    This is the proper format for JPEG encoding.
    
    In YUV422: U and V are subsampled by 2 in horizontal direction
    In YUV444: All channels have full resolution
    """
    arr = np.frombuffer(data, dtype=np.uint8)
    expected = IMAGE_WIDTH * IMAGE_HEIGHT * 2
    if arr.size != expected:
        raise ValueError(f"Got {arr.size} bytes, expected {expected}")
    
    raw = arr.reshape((IMAGE_HEIGHT, IMAGE_WIDTH, 2))
    
    # Create YUV444 arrays
    Y = np.zeros((IMAGE_HEIGHT, IMAGE_WIDTH), dtype=np.uint8)
    U = np.zeros((IMAGE_HEIGHT, IMAGE_WIDTH), dtype=np.uint8)
    V = np.zeros((IMAGE_HEIGHT, IMAGE_WIDTH), dtype=np.uint8)
    
    if format_type == 'YUYV':
        # YUYV: even columns are Y+U, odd columns are Y+V
        Y[:, 0::2] = raw[:, 0::2, 0]  # Y from even positions
        Y[:, 1::2] = raw[:, 1::2, 0]  # Y from odd positions
        U[:, 0::2] = raw[:, 0::2, 1]  # U from even columns
        U[:, 1::2] = raw[:, 0::2, 1]  # Duplicate U to odd columns (upsampling)
        V[:, 0::2] = raw[:, 1::2, 1]  # V from odd columns
        V[:, 1::2] = raw[:, 1::2, 1]  # Duplicate V to even columns (upsampling)
    elif format_type == 'UYVY':
        # UYVY: even columns are U+Y, odd columns are V+Y
        U[:, 0::2] = raw[:, 0::2, 0]  # U from even positions
        U[:, 1::2] = raw[:, 0::2, 0]  # Duplicate U
        Y[:, 0::2] = raw[:, 0::2, 1]  # Y from even positions
        Y[:, 1::2] = raw[:, 1::2, 1]  # Y from odd positions
        V[:, 0::2] = raw[:, 1::2, 0]  # V from odd positions
        V[:, 1::2] = raw[:, 1::2, 0]  # Duplicate V
    else:
        raise ValueError(f"YUV444 conversion not implemented for {format_type}")
    
    # Stack into YUV image (3 channels)
    yuv444 = np.stack([Y, U, V], axis=2)
    return yuv444


def yuv444_to_jpeg(yuv444_data, quality=JPEG_QUALITY):
    """
    Convert YUV444 image directly to JPEG using PIL's JPEG encoder.
    
    PIL's JPEG encoder:
    - Uses proper YCbCr (equivalent to YUV) color space
    - Applies MCU (Minimum Coding Unit) based processing
    - Uses Huffman coding for entropy compression
    - Applies quantization based on quality level
    
    Args:
        yuv444_data: YUV444 image array (H x W x 3)
        quality: JPEG quality (1-100)
    
    Returns:
        tuple: (jpeg_bytes, jpeg_image_for_display, compression_ratio, jpeg_size_kb)
    """
    # Convert YUV444 to PIL Image (YUV format)
    # PIL expects uint8 data in YUV format
    yuv_data_uint8 = yuv444_data.astype(np.uint8)
    
    # Flatten for PIL
    yuv_flat = yuv_data_uint8.tobytes()
    
    # Create PIL Image from YUV
    pil_img = Image.frombytes('YCbCr', (IMAGE_WIDTH, IMAGE_HEIGHT), yuv_flat)
    
    # Encode to JPEG with specified quality
    # This applies:
    # 1. DCT (Discrete Cosine Transform)
    # 2. Quantization with quality-based tables
    # 3. Huffman coding for entropy compression
    jpeg_buffer = io.BytesIO()
    pil_img.save(jpeg_buffer, format='JPEG', quality=quality, optimize=True)
    jpeg_bytes = jpeg_buffer.getvalue()
    
    # Decode JPEG back to BGR for display
    jpeg_array = np.frombuffer(jpeg_bytes, dtype=np.uint8)
    jpeg_image_bgr = cv2.imdecode(jpeg_array, cv2.IMREAD_COLOR)
    
    # Calculate compression ratio and size
    raw_size = yuv444_data.nbytes
    jpeg_size = len(jpeg_bytes)
    compression_ratio = (1 - jpeg_size / raw_size) * 100
    jpeg_size_kb = jpeg_size / 1024
    
    return jpeg_bytes, jpeg_image_bgr, compression_ratio, jpeg_size_kb


# Create a socket object
with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server_socket:
    server_socket.bind((HOST, PORT))
    server_socket.listen()
    print(f"\nServer is listening on {HOST}:{PORT}...")
    print(f"Expecting YUV422 {YUV_FORMAT} ({IMAGE_WIDTH}x{IMAGE_HEIGHT}) images\n")

    client_socket, client_address = server_socket.accept()
    
    # Create windows
    cv2.namedWindow('Live Stream - YUV422 (RAW)', cv2.WINDOW_NORMAL)
    cv2.resizeWindow('Live Stream - YUV422 (RAW)', 640, 480)
    
    if ENABLE_JPEG:
        cv2.namedWindow('Live Stream - YUV422 (JPEG)', cv2.WINDOW_NORMAL)
        cv2.resizeWindow('Live Stream - YUV422 (JPEG)', 640, 480)
    
    print(f"Connected by {client_address}")
    print(f"Expected frame size: {IMAGE_WIDTH * IMAGE_HEIGHT * 2} bytes")
    print(f"JPEG: {'Enabled (Quality: ' + str(JPEG_QUALITY) + ')' if ENABLE_JPEG else 'Disabled'}\n")
    
    prev_time = time.time()
    frames_in_fps = 0
    frame_count = 1
    start_time = 0
    cfps = 0.0
    fps = 0.0
    cthroughput = 0.0
    compression_stats = {'total_bytes': 0, 'total_jpeg_bytes': 0, 'frame_count': 0}
    
    with client_socket:
        print(f"Connected by {client_address}")
        total_bytes = 0
        bytes_in_period = 0
        throughput = 0.0
        expected_frame_size = IMAGE_WIDTH * IMAGE_HEIGHT * 2  # YUV422: 2 bytes per pixel
        print(f"Expected frame size: {expected_frame_size} bytes")
        
        while True:
            data = client_socket.recv(3)
            frame_size = int.from_bytes(data)
            # Validate frame size
            print(f'Receiving frame size {frame_size}')
            rx_start_time = time.time()
            data = b''
            while len(data) < frame_size:
                chunk = client_socket.recv(frame_size - len(data))
                if not chunk: break
                data += chunk
            print(f'Received frame in {(time.time()-rx_start_time):.3f}s, frame count: {frame_count}')
            if start_time == 0:
                start_time = time.perf_counter()
            bytes_in_period += len(data)
            
            # Decode YUV422 raw data
            try:
                image_raw = yuv422_to_bgr888(data, YUV_FORMAT)
            except Exception as e:
                print(f"Error decoding YUV422: {e}")
                break
            
            # Convert to JPEG if enabled
            image_jpeg = None
            jpeg_size_kb = 0
            compression_ratio = 0
            
            if ENABLE_JPEG:
                try:
                    yuv444_data = yuv422_to_yuv444(data, YUV_FORMAT)
                    jpeg_bytes, image_jpeg, compression_ratio, jpeg_size_kb = yuv444_to_jpeg(yuv444_data, JPEG_QUALITY)
                    compression_stats['total_bytes'] += len(data)
                    compression_stats['total_jpeg_bytes'] += len(jpeg_bytes)
                    compression_stats['frame_count'] += 1
                except Exception as e:
                    print(f"Error encoding to JPEG: {e}")
            
            frames_in_fps += 1
            curr_time = time.time()
            elapsed = curr_time - prev_time
            elapsed_since_start = time.perf_counter() - start_time
            if elapsed >= 0.5: # calc and update fps & throughput every 500ms 
                fps = frames_in_fps / elapsed
                cfps = frame_count / elapsed_since_start
                throughput = bytes_in_period / elapsed
                total_bytes += bytes_in_period
                cthroughput = total_bytes / elapsed_since_start
                prev_time = curr_time
                frames_in_fps = 0
                bytes_in_period = 0
                avg_compression = (1 - compression_stats['total_jpeg_bytes'] / compression_stats['total_bytes']) * 100 if compression_stats['total_bytes'] > 0 else 0
                print(f"Time: {elapsed_since_start:.1f}s, Avg FPS: {cfps:.2f}, Avg Throughput: {int((cthroughput*8)/1000)} kbps, Avg Compression: {avg_compression:.1f}%")
            
            # Display raw image
            cv2.putText(image_raw, f"FPS: {fps:.2f}", (5, 15), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image_raw, f"Avg FPS: {cfps:.2f}", (5, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image_raw, f"Throughput: {int((throughput*8)/1000)} kbps", (5, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image_raw, f"Avg: {int((cthroughput*8)/1000)} kbps", (5, 60), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image_raw, f"YUV422 RAW ({YUV_FORMAT})", (5, 75), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.imshow('Live Stream - YUV422 (RAW)', image_raw)
            
            # Display JPEG image if enabled
            if ENABLE_JPEG and image_jpeg is not None:
                cv2.putText(image_jpeg, f"FPS: {fps:.2f}", (5, 15), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                cv2.putText(image_jpeg, f"Avg FPS: {cfps:.2f}", (5, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                cv2.putText(image_jpeg, f"JPEG Size: {jpeg_size_kb:.2f} KB", (5, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                cv2.putText(image_jpeg, f"Compression: {compression_ratio:.1f}%", (5, 60), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                cv2.putText(image_jpeg, f"YUV->JPEG Q{JPEG_QUALITY} (MCU+Huffman)", (5, 75), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                cv2.imshow('Live Stream - YUV422 (JPEG)', image_jpeg)
            
            frame_count += 1
            try:
                key = cv2.waitKey(1)
                if key == 27:  # ESC to exit
                    cv2.destroyAllWindows()
                    print("\nExiting...")
                    exit()
            except cv2.error as e:
                print(f"Error displaying image: {e}")
                continue
