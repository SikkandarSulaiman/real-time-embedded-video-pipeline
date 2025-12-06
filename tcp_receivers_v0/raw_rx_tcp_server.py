import socket
import numpy
import time
import cv2
import sys

HOST = socket.gethostbyname(socket.gethostname())
if len(sys.argv) > 1:
    HOST = sys.argv[1]
PORT = 65432
IMAGE_WIDTH = 320
IMAGE_HEIGHT = 240

def rgb565_to_bgr888(data):
    """Convert RGB565 raw data to BGR888 format for OpenCV"""
    # Convert bytes to uint16 array
    arr = numpy.frombuffer(data, dtype=numpy.uint16)
    
    # Extract color components from RGB565
    r = ((arr >> 11) & 0x1F) << 3  # Red: bits 15-11
    g = ((arr >> 5) & 0x3F) << 2   # Green: bits 10-5
    b = (arr & 0x1F) << 3          # Blue: bits 4-0
    
    # Reshape to image dimensions
    r = r.reshape((IMAGE_HEIGHT, IMAGE_WIDTH))
    g = g.reshape((IMAGE_HEIGHT, IMAGE_WIDTH))
    b = b.reshape((IMAGE_HEIGHT, IMAGE_WIDTH))
    
    # Stack into BGR format for OpenCV (OpenCV uses BGR, not RGB)
    image = cv2.merge([b, g, r])
    return image.astype(numpy.uint8)

# Create a socket object
with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server_socket:
    server_socket.bind((HOST, PORT))
    server_socket.listen()
    print(f"Server is listening on {HOST}:{PORT}...")

    client_socket, client_address = server_socket.accept()
    cv2.namedWindow('Live Stream', cv2.WINDOW_NORMAL)
    prev_time = time.time()
    frames_in_fps = 0
    frame_count = 1
    start_time = 0
    cfps = 0.0
    fps = 0.0
    cthroughput = 0.0
    with client_socket:
        print(f"Connected by {client_address}")
        total_bytes = 0
        bytes_in_period = 0
        throughput = 0.0
        while True:
            data = client_socket.recv(3)
            frame_size = int.from_bytes(data)
            # frame_size = 96112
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
            
            # Decode RGB565 raw data
            try:
                image = rgb565_to_bgr888(data)
            except Exception as e:
                print(f"Error decoding RGB565: {e}")
                break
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
                print(f"Time since start: {elapsed_since_start}, Rxd bytes: {total_bytes}, Avg FPS: {cfps:.03}, Avg Throughput: {int((cthroughput*8)/1000)} kbps")
            cv2.putText(image, f"FPS: {fps:.03}", (5, 15), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Avg FPS: {cfps:.03}", (5, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Throughput: {int((throughput*8)/1000)} kbps", (5, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Avg Throughput: {int((cthroughput*8)/1000)} kbps", (5, 60), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)

            frame_count += 1
            try:
                cv2.imshow('Live Stream', image)
            except cv2.error as e:
                print(f"Error displaying image: {e}")
                continue
            key = cv2.waitKey(1)
            if key == 27:
                cv2.destroyAllWindows()
                exit()
