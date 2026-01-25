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
BLOCK_SIZE = 24576  # 24KB chunks to match STM32/nRF
DROP_BLOCKS = 2     # Drop after 2 blocks (48KB) if no valid image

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
    frame_count = 1
    start_time = 0
    cfps = 0.0
    fps = 0.0
    cthroughput = 0.0
    chunk_count = 0
    total_chunk_rx_time = 0.0
    cchunk_rx_time = 0.0
    with client_socket:
        print(f"Connected by {client_address}")
        total_bytes = 0
        bytes_in_period = 0
        throughput = 0.0
        rx_buffer = bytearray()
        blocks_since_image = 0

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

        while True:
            chunk_start_time = time.perf_counter()
            data = recv_exact(client_socket, BLOCK_SIZE)
            if data is None:
                print("Connection closed by client")
                break

            if start_time == 0:
                start_time = time.perf_counter()
            bytes_in_period += len(data)
            rx_buffer.extend(data)
            blocks_since_image += 1

            # Debug: Show first 16 bytes of each block
            if blocks_since_image <= 3:
                hex_preview = ' '.join(f'{b:02X}' for b in data[:16])
                print(f"Block {blocks_since_image}: {hex_preview}...")

            jpeg_data = None
            soi = rx_buffer.find(b"\xFF\xD8")
            if soi != -1:
                if soi > 0:
                    del rx_buffer[:soi]
                eoi = rx_buffer.find(b"\xFF\xD9", 2)
                if eoi != -1:
                    jpeg_data = bytes(rx_buffer[:eoi + 2])
                    print(f"Found complete JPEG: {len(jpeg_data)} bytes")
                    del rx_buffer[:eoi + 2]
                else:
                    # Debug: show how much data we have while waiting for EOI
                    if blocks_since_image % 4 == 0:  # Print every 4 blocks
                        print(f"Waiting for EOI... Buffer size: {len(rx_buffer)} bytes, blocks: {blocks_since_image}")

            if jpeg_data is None and blocks_since_image >= DROP_BLOCKS:
                print(f"No valid image in {DROP_BLOCKS} blocks (buffer: {len(rx_buffer)} bytes), dropping buffer")
                # Show last 16 bytes to check if EOI might be there
                if len(rx_buffer) > 16:
                    hex_end = ' '.join(f'{b:02X}' for b in rx_buffer[-16:])
                    print(f"Buffer end: ...{hex_end}")
                rx_buffer.clear()
                blocks_since_image = 0
                continue

            if jpeg_data is None:
                continue

            total_chunk_rx_time += (time.perf_counter() - chunk_start_time)
            chunk_count += 1

            image_data = numpy.frombuffer(jpeg_data, dtype=numpy.uint8)
            image = cv2.imdecode(image_data, cv2.IMREAD_COLOR)
            if image is None:
                continue

            frames_in_fps += 1
            frame_count += 1
            blocks_since_image = 0

            curr_time = time.time()
            elapsed = curr_time - prev_time
            elapsed_since_start = time.perf_counter() - start_time
            if elapsed >= 0.5:  # calc and update fps & throughput every 500ms
                fps = frames_in_fps / elapsed
                cfps = frame_count / elapsed_since_start
                throughput = bytes_in_period / elapsed
                total_bytes += bytes_in_period
                cthroughput = total_bytes / elapsed_since_start
                cchunk_rx_time = total_chunk_rx_time / chunk_count
                prev_time = curr_time
                frames_in_fps = 0
                bytes_in_period = 0
                print(f"Time since start: {elapsed_since_start}, Rxd bytes: {total_bytes}, Avg FPS: {cfps:.03}, Avg Throughput: {int((cthroughput*8)/1000)} kbps, Avg Chunk RX Time: {int(cchunk_rx_time*1000)} ms")

            cv2.putText(image, f"FPS: {fps:.03}", (5, 15), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Avg FPS: {cfps:.03}", (5, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Throughput: {int((throughput*8)/1000)} kbps", (5, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Avg Throughput: {int((cthroughput*8)/1000)} kbps", (5, 60), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)

            try:
                cv2.imshow('Live Stream', image)
            except cv2.error as e:
                print(f"Error displaying image: {e}")
                continue
            key = cv2.waitKey(1)
            if key == 27:
                cv2.destroyAllWindows()
                exit()
