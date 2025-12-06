// #define SAVE_IMAGE
#define PC_TX_FRAME

#define RX_BUFFER_SIZE (512*1024)
#define MIN_JPEG_FRAME_SIZE (16*1024)
#define MAX_JPEG_FRAME_SIZE RX_BUFFER_SIZE

#define ERR (-1)
#define SUCCESS (0)

#if 1
#define SNAPSHOT_MODE_RX
#else
#define CONTINUOUS_MODE_RX
#endif

