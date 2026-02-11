import socket
import sys
import time

import cv2
import numpy as np

HOST = socket.gethostbyname(socket.gethostname())
if len(sys.argv) > 1:
    HOST = sys.argv[1]

PORT = 65432
FRAME_SIZE_BYTES = 17180


def recv_exact(sock: socket.socket, size: int) -> bytearray | None:
    buf = bytearray(size)
    view = memoryview(buf)
    offset = 0
    while offset < size:
        nbytes = sock.recv_into(view[offset:], size - offset)
        if nbytes == 0:
            return None
        offset += nbytes
    return buf


with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as server_socket:
    server_socket.bind((HOST, PORT))
    server_socket.listen(1)
    print(f"Server is listening on {HOST}:{PORT} (frame={FRAME_SIZE_BYTES} bytes)...")

    client_socket, client_address = server_socket.accept()

    # Optimize TCP for low latency / higher buffering
    client_socket.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
    client_socket.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 262144)
    print("TCP optimizations applied: TCP_NODELAY=1, SO_RCVBUF=256KB")

    cv2.namedWindow("Live Stream", cv2.WINDOW_NORMAL)

    with client_socket:
        print(f"Connected by {client_address}")

        t_start = None
        t_last_stats = time.perf_counter()

        frame_num = 0
        frames_in_period = 0
        bytes_in_period = 0
        total_bytes = 0

        fps = 0.0
        avg_fps = 0.0
        throughput = 0.0
        avg_throughput = 0.0

        while True:
            frame_bytes = recv_exact(client_socket, FRAME_SIZE_BYTES)
            if frame_bytes is None:
                print("Connection closed by client")
                break

            now = time.perf_counter()
            if t_start is None:
                t_start = now
                t_last_stats = now

            frame_num += 1
            frames_in_period += 1
            bytes_in_period += FRAME_SIZE_BYTES
            total_bytes += FRAME_SIZE_BYTES

            image_data = np.frombuffer(frame_bytes, dtype=np.uint8)
            print(f"First 10 bytes: {image_data[:10].tobytes().hex()}")
            print(f"Last 10 bytes: {image_data[-10:].tobytes().hex()}")
            image = cv2.imdecode(image_data, cv2.IMREAD_COLOR)
            if image is None:
                print(f"Frame {frame_num}: JPEG decode failed ({FRAME_SIZE_BYTES} bytes received)")
                continue

            cv2.putText(image, f"FPS: {fps:.2f}", (5, 15), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Avg FPS: {avg_fps:.2f}", (5, 30), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Throughput: {int((throughput * 8) / 1000)} kbps", (5, 45), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Avg Throughput: {int((avg_throughput * 8) / 1000)} kbps", (5, 60), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)
            cv2.putText(image, f"Frame #{frame_num} ({FRAME_SIZE_BYTES} bytes)", (5, 75), cv2.FONT_HERSHEY_SIMPLEX, 0.5, (0, 255, 0), 2)

            cv2.imshow("Live Stream", image)

            # Update statistics every 500 ms
            elapsed = now - t_last_stats
            if elapsed >= 0.5 and t_start is not None:
                fps = frames_in_period / elapsed
                throughput = bytes_in_period / elapsed

                total_elapsed = now - t_start
                avg_fps = frame_num / total_elapsed if total_elapsed > 0 else 0.0
                avg_throughput = total_bytes / total_elapsed if total_elapsed > 0 else 0.0

                print(
                    f"Stats: Avg FPS={avg_fps:.2f}, Avg Throughput={int((avg_throughput * 8) / 1000)} kbps"
                )

                frames_in_period = 0
                bytes_in_period = 0
                t_last_stats = now

            key = cv2.waitKey(1)
            if key == 27:  # ESC key
                break

    cv2.destroyAllWindows()
