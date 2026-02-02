import socket
import numpy
import time
import cv2
import sys

print(sys.argv)
HOST = socket.gethostbyname(socket.gethostname())
if len(sys.argv) > 1:
    HOST = sys.argv[1]
PORT = 65432
RX_CHUNK_LEN = 20480
MAX_BUFFER_SIZE = 10 * RX_CHUNK_LEN

# Create a socket object
with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server_socket:
    server_socket.bind((HOST, PORT))
    server_socket.listen()
    print(f"Server is listening on {HOST}:{PORT}...")

    client_socket, client_address = server_socket.accept()
    
    # Optimize TCP for low latency
    client_socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    # Increase receive buffer to 256KB
    client_socket.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 262144)
    print(f"TCP optimizations applied: TCP_NODELAY=1, SO_RCVBUF=256KB")
    cv2.namedWindow('Live Stream', cv2.WINDOW_NORMAL)
    prev_time = time.time()
    frames_in_fps = 0
    frame_count = 0
    start_time = 0
    cfps = 0.0
    fps = 0.0
    cthroughput = 0.0
    total_chunk_rx_time = 0.0
    
    with client_socket:
        print(f"Connected by {client_address}")
        total_bytes = 0
        bytes_in_period = 0
        throughput = 0.0

        def recv_exact(sock, size):
            data = bytearray(size)
            view = memoryview(data)
            offset = 0
            while offset < size:
                nbytes = sock.recv_into(view[offset:], size - offset)
                if nbytes == 0:
                    return None
                offset += nbytes
            return bytes(data)

        frame_num = 0
        rx_buffer = bytearray()  # Accumulation buffer for synchronization
        
        while True:
            frame_start_time = time.perf_counter()
            
            # Receive 20KB chunk
            chunk_data = recv_exact(client_socket, RX_CHUNK_LEN)
            if chunk_data is None:
                print("Connection closed by client")
                break

            if start_time == 0:
                start_time = time.perf_counter()
            
            # Count this chunk toward metrics
            bytes_in_period += len(chunk_data)
            total_bytes += len(chunk_data)
            
            # Append to accumulation buffer
            rx_buffer.extend(chunk_data)
            
            # Limit buffer size to prevent unbounded growth
            if len(rx_buffer) > MAX_BUFFER_SIZE:
                # Drop oldest data to maintain buffer within limits
                excess = len(rx_buffer) - MAX_BUFFER_SIZE
                del rx_buffer[:excess]
                print(f"Buffer exceeded {MAX_BUFFER_SIZE} bytes, dropped {excess} bytes")
            
            chunk_rx_time = time.perf_counter() - frame_start_time
            total_chunk_rx_time += chunk_rx_time
            
            # Try to find and decode a valid JPEG in the buffer
            # Look for JPEG start marker (0xFF 0xD8)
            soi_index = rx_buffer.find(b'\xFF\xD8')
            
            if soi_index != -1:
                # Found JPEG start, look for JPEG end marker (0xFF 0xD9)
                eoi_index = rx_buffer.find(b'\xFF\xD9', soi_index + 2)
                
                if eoi_index != -1:
                    # Complete JPEG found
                    jpeg_data = bytes(rx_buffer[soi_index:eoi_index + 2])
                    
                    # Try to decode
                    image_data = numpy.frombuffer(jpeg_data, dtype=numpy.uint8)
                    image = cv2.imdecode(image_data, cv2.IMREAD_COLOR)
                    
                    if image is not None:
                        # Valid JPEG - display it
                        frame_num += 1
                        frames_in_fps += 1
                        frame_count += 1
                        
                        cv2.putText(image, f"FPS: {fps:.2f}", (5, 15), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                        cv2.putText(image, f"Avg FPS: {cfps:.2f}", (5, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                        cv2.putText(image, f"Throughput: {int((throughput*8)/1000)} kbps", (5, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                        cv2.putText(image, f"Avg Throughput: {int((cthroughput*8)/1000)} kbps", (5, 60), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                        cv2.putText(image, f"Frame #{frame_num} ({len(jpeg_data)} bytes)", (5, 75), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
                        
                        try:
                            cv2.imshow('Live Stream', image)
                        except cv2.error as e:
                            print(f"Error displaying image: {e}")
                        
                        # Drop buffer up to and including the displayed image
                        del rx_buffer[:eoi_index + 2]
                        print(f"Frame {frame_num}: Displayed JPEG ({len(jpeg_data)} bytes), buffer cleared to {len(rx_buffer)} bytes")
                    else:
                        # Invalid JPEG decode, drop up to EOI and continue
                        del rx_buffer[:eoi_index + 2]
                        print(f"Found JPEG markers but decode failed, dropped {eoi_index + 2} bytes")
            
            # Update statistics every 500ms
            curr_time = time.time()
            elapsed = curr_time - prev_time
            elapsed_since_start = time.perf_counter() - start_time
            
            if elapsed >= 0.5:
                fps = frames_in_fps / elapsed
                cfps = frame_count / elapsed_since_start if frame_count > 0 else 0
                throughput = bytes_in_period / elapsed
                cthroughput = total_bytes / elapsed_since_start
                cavg_frame_rx_time = total_chunk_rx_time / max(frame_count, 1)
                prev_time = curr_time
                frames_in_fps = 0
                bytes_in_period = 0
                print(f"Stats: Avg FPS={cfps:.2f}, Throughput={int((cthroughput*8)/1000)} kbps, Buffer={len(rx_buffer)} bytes")
            
            key = cv2.waitKey(1)
            if key == 27:  # ESC key
                cv2.destroyAllWindows()
                exit()
