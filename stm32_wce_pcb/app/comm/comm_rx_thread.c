#include "comm_rx_thread.h"
#include "serial_log.h"
#include "main.h"
#include "cmsis_os2.h"
#include "message.h"

extern SPI_HandleTypeDef hspi2;

static osMessageQueueId_t comm_rx_queue = NULL;

void comm_rx_thread_entry(void* argument)
{
    HAL_StatusTypeDef hal_status;
    osStatus_t os_status;
    MSG_T rx_msg;

    comm_rx_queue = osMessageQueueNew(4, sizeof(MSG_T), NULL);
    if (comm_rx_queue == NULL) {
        uprintf("%s:%d, Failed to create comm rx queue\r\n", __FILE__, __LINE__);
        return;
    }

    while (1) {
        os_status = osMessageQueueGet(comm_rx_queue, &rx_msg, NULL, 1);
        if (os_status == osOK) {
            switch (rx_msg.msg_id) {
                case MSG_EXAMPLE:
                    // Handle example message
                    break;

                default:
                    uprintf("%s:%d, Unknown message ID: %d\r\n", __FILE__, __LINE__, rx_msg.msg_id);
                    break;
            }
        } else if (os_status != osErrorTimeout) {
            uprintf("%s:%d, Failed to get message from comm rx queue\r\n", __FILE__, __LINE__);
        }
    }
}
