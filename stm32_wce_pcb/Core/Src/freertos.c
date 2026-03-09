/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * File Name          : freertos.c
  * Description        : Code for freertos applications
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2025 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "FreeRTOS.h"
#include "task.h"
#include "main.h"
#include "cmsis_os.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "image_flow_coordinator.h"
#include "control_flow_coordinator.h"
#include "message.h"
#include "serial_log.h"
/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
typedef StaticTask_t osStaticThreadDef_t;
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN Variables */
extern osMessageQueueId_t ifc_msg_queue;
extern osMessageQueueId_t cfc_msg_queue;
extern osMessageQueueId_t capture_msg_queue;
extern osMessageQueueId_t jpeg_msg_queue;
extern osMessageQueueId_t spi_channel_queue;

/* Master task queue for ACK tracking */
osMessageQueueId_t master_task_queue = NULL;

/* External message queues for control flow */
osMessageQueueId_t external_rx_queue = NULL;
osMessageQueueId_t external_tx_queue = NULL;

osThreadId_t ifcThreadHandle;
const osThreadAttr_t ifcThread_attributes = {
  .name = "ifcThread",
  .stack_size = 1024 * 4,
  .priority = (osPriority_t) osPriorityHigh,
};

osThreadId_t cfcThreadHandle;
const osThreadAttr_t cfcThread_attributes = {
  .name = "cfcThread",
  .stack_size = 1024 * 4,
  .priority = (osPriority_t) osPriorityNormal,
};

osThreadId_t captureThreadHandle;
const osThreadAttr_t captureThread_attributes = {
  .name = "captureThread",
  .stack_size = 1024 * 4,
  .priority = (osPriority_t) osPriorityNormal,
};

osThreadId_t jpegThreadHandle;
const osThreadAttr_t jpegThread_attributes = {
  .name = "jpegThread",
  .stack_size = 2048 * 4,
  .priority = (osPriority_t) osPriorityNormal,
};

osThreadId_t frameTxThreadHandle;
const osThreadAttr_t frameTxThread_attributes = {
  .name = "frameTxThread",
  .stack_size = 1024 * 4,
  .priority = (osPriority_t) osPriorityAboveNormal1,
};

osThreadId_t masterThreadHandle;
const osThreadAttr_t masterThread_attributes = {
  .name = "masterThread",
  .stack_size = 1024 * 4,
  .priority = (osPriority_t) osPriorityNormal,
};
/* USER CODE END Variables */
/* Definitions for defaultTask */
osThreadId_t defaultTaskHandle;
uint32_t defaultTaskBuffer[ 256 ];
osStaticThreadDef_t defaultTaskControlBlock;
const osThreadAttr_t defaultTask_attributes = {
  .name = "defaultTask",
  .cb_mem = &defaultTaskControlBlock,
  .cb_size = sizeof(defaultTaskControlBlock),
  .stack_mem = &defaultTaskBuffer[0],
  .stack_size = sizeof(defaultTaskBuffer),
  .priority = (osPriority_t) osPriorityNormal,
};

/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN FunctionPrototypes */
void MasterThread(void *argument);
/* USER CODE END FunctionPrototypes */

void StartDefaultTask(void *argument);

extern void MX_USB_DEVICE_Init(void);
void MX_FREERTOS_Init(void); /* (MISRA C 2004 rule 8.1) */

/**
  * @brief  FreeRTOS initialization
  * @param  None
  * @retval None
  */
void MX_FREERTOS_Init(void) {
  /* USER CODE BEGIN Init */
  osMessageQueueAttr_t msg_queue_attr = {.name = "master_task_queue"};
  master_task_queue = osMessageQueueNew(16, sizeof(MSG_T), &msg_queue_attr);
  msg_queue_attr.name = "ifc_msg_queue";
  ifc_msg_queue = osMessageQueueNew(6, sizeof(MSG_T), &msg_queue_attr);
  msg_queue_attr.name = "cfc_msg_queue";
  cfc_msg_queue = osMessageQueueNew(6, sizeof(MSG_T), &msg_queue_attr);
  msg_queue_attr.name = "capture_msg_queue";
  capture_msg_queue = osMessageQueueNew(3, sizeof(MSG_T), &msg_queue_attr);
  msg_queue_attr.name = "jpeg_msg_queue";
  jpeg_msg_queue = osMessageQueueNew(3, sizeof(MSG_T), &msg_queue_attr);
  msg_queue_attr.name = "spi_channel_queue";
  spi_channel_queue = osMessageQueueNew(3, sizeof(MSG_T), &msg_queue_attr);
  
  /* External message queues for control flow */
  msg_queue_attr.name = "external_rx_queue";
  external_rx_queue = osMessageQueueNew(8, sizeof(MSG_T), &msg_queue_attr);
  msg_queue_attr.name = "external_tx_queue";
  external_tx_queue = osMessageQueueNew(8, sizeof(MSG_T), &msg_queue_attr);
  /* USER CODE END Init */

  /* USER CODE BEGIN RTOS_MUTEX */
  /* add mutexes, ... */
  /* USER CODE END RTOS_MUTEX */

  /* USER CODE BEGIN RTOS_SEMAPHORES */
  /* add semaphores, ... */
  /* USER CODE END RTOS_SEMAPHORES */

  /* USER CODE BEGIN RTOS_TIMERS */
  /* start timers, add new ones, ... */
  /* USER CODE END RTOS_TIMERS */

  /* USER CODE BEGIN RTOS_QUEUES */
  /* add queues, ... */
  /* USER CODE END RTOS_QUEUES */

  /* Create the thread(s) */
  /* creation of defaultTask */
  defaultTaskHandle = osThreadNew(StartDefaultTask, NULL, &defaultTask_attributes);

  /* USER CODE BEGIN RTOS_THREADS */
  ifcThreadHandle = osThreadNew(ImageFlowCoordinator, NULL, &ifcThread_attributes);
  if (ifcThreadHandle == NULL) {
      // uprintf("Failed to create ImageFlowCoordinator\r\n");
  }

  cfcThreadHandle = osThreadNew(ControlFlowCoordinator, NULL, &cfcThread_attributes);
  if (cfcThreadHandle == NULL) {
      // uprintf("Failed to create ControlFlowCoordinator\r\n");
  }

  captureThreadHandle = osThreadNew(CaptureThread, NULL, &captureThread_attributes);
  if (captureThreadHandle == NULL) {
      // uprintf("Failed to create CaptureThread\r\n");
  }

  jpegThreadHandle = osThreadNew(JpegThread, NULL, &jpegThread_attributes);
  if (jpegThreadHandle == NULL) {
      // uprintf("Failed to create JpegThread\r\n");
  }

  frameTxThreadHandle = osThreadNew(SpiChannelThread, NULL, &frameTxThread_attributes);
  if (frameTxThreadHandle == NULL) {
      // uprintf("Failed to create TxThread\r\n");
  }

  /* Create master thread to handle initialization sequence */
  masterThreadHandle = osThreadNew(MasterThread, NULL, &masterThread_attributes);
  if (masterThreadHandle == NULL) {
      // uprintf("Failed to create MasterThread\r\n");
  }
  /* USER CODE END RTOS_THREADS */

  /* USER CODE BEGIN RTOS_EVENTS */
  /* add events, ... */
  /* USER CODE END RTOS_EVENTS */

}

/* USER CODE BEGIN Header_StartDefaultTask */
/**
  * @brief  Function implementing the defaultTask thread.
  * @param  argument: Not used
  * @retval None
  */
/* USER CODE END Header_StartDefaultTask */
void StartDefaultTask(void *argument)
{
  /* init code for USB_DEVICE */
  MX_USB_DEVICE_Init();
  /* USER CODE BEGIN StartDefaultTask */
  /* Infinite loop */
  for(;;)
  {
    osDelay(1000);
  }
  /* USER CODE END StartDefaultTask */
}

/* Private application code --------------------------------------------------*/
/* USER CODE BEGIN Application */

/**
 * Helper function to send command (ACK will be received via master_task_queue)
 */
static void send_command(osMessageQueueId_t queue, uint8_t dest_task, uint8_t cmd)
{
    MSG_T msg;
    msg_init(&msg);
    msg.src_task = TASK_MAIN;  /* Set src so ACKs route back to master */
    msg.dest_task = dest_task;
    msg.cmd = cmd;
    msg.priority = PRIO_NORMAL;
    msg.scope = SCOPE_PRIVATE;  /* Internal message */
    
    if (osMessageQueuePut(queue, &msg, PRIO_NORMAL, 100) != osOK) {
        uprintf("MASTER: Failed to send CMD 0x%02X to task 0x%02X\r\n", cmd, dest_task);
    }
}

/**
 * Master thread - handles initialization and startup sequence with ACK tracking
 */
void MasterThread(void *argument)
{
    /* Wait for USB CDC enumeration to complete (typically 500-800ms) */
    /* Try printing periodically to detect when USB is ready */
    for (int i = 0; i < 15; i++) {
        osDelay(100);
        uprintf("MASTER: Waiting for USB CDC... %d\r\n", i);
    }
    
    uprintf("\r\n====================================\r\n");
    uprintf("MASTER: Thread started\r\n");
    uprintf("====================================\r\n\r\n");
    
    /* Wait for all threads to be created and ready */
    osDelay(100);
    
    uprintf("MASTER: Starting 3-stage initialization\r\n\r\n");
    
    /* ======================================== */
    /* Stage 1: Send INIT to all threads       */
    /* ======================================== */
    uprintf("MASTER: Stage 1 - Sending INIT to all coordinators and channels\r\n");
    
    /* Send INIT to all threads */
    send_command(cfc_msg_queue, TASK_CONTROL_FLOW_COORD, CMD_INIT);
    send_command(ifc_msg_queue, TASK_IMAGE_FLOW_COORD, CMD_INIT);
    send_command(spi_channel_queue, TASK_SPI_CHANNEL, CMD_INIT);
    
    /* Wait for INIT ACKs from all threads */
    bool cfc_init_ack = false;
    bool ifc_init_ack = false;
    bool spi_init_ack = false;
    uint32_t timeout = 0;
    
    while ((!cfc_init_ack || !ifc_init_ack || !spi_init_ack) && timeout < 100) {
        MSG_T msg;
        if (osMessageQueueGet(master_task_queue, &msg, NULL, 100) == osOK) {
            if (msg.cmd == CMD_INIT) {
                if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
                    cfc_init_ack = (msg.ack > 0);
                    if (cfc_init_ack) {
                        uprintf("MASTER: CFC initialized\r\n");
                    }
                } else if (msg.dest_task == TASK_IMAGE_FLOW_COORD) {
                    ifc_init_ack = (msg.ack > 0);
                    if (ifc_init_ack) {
                        uprintf("MASTER: IFC initialized (camera ready)\r\n");
                    }
                } else if (msg.dest_task == TASK_SPI_CHANNEL) {
                    spi_init_ack = (msg.ack > 0);
                    if (spi_init_ack) {
                        uprintf("MASTER: SPI channel initialized\r\n");
                    } else {
                        uprintf("MASTER: SPI channel init failed\r\n");
                    }
                }
            }
        }
        timeout++;
    }
    
    if (timeout >= 100) {
        uprintf("MASTER: Stage 1 timeout - not all threads responded\r\n");
    } else {
        uprintf("MASTER: Stage 1 complete - All threads initialized\r\n");
    }
    uprintf("\r\n");
    
    /* Wait before starting Stage 2 */
    osDelay(200);
    
    /* ======================================== */
    /* Stage 2: Send START to threads          */
    /* ======================================== */
    uprintf("MASTER: Stage 2 - Sending START to coordinators and channels\r\n");
    
    /* Send START to threads in proper order */
    send_command(spi_channel_queue, TASK_SPI_CHANNEL, CMD_START);
    send_command(cfc_msg_queue, TASK_CONTROL_FLOW_COORD, CMD_START);
    
    /* Wait for START ACKs */
    bool cfc_start_ack = false;
    bool spi_start_ack = false;
    timeout = 0;
    
    while ((!cfc_start_ack || !spi_start_ack) && timeout < 100) {
        MSG_T msg;
        if (osMessageQueueGet(master_task_queue, &msg, NULL, 100) == osOK) {
            if (msg.cmd == CMD_START) {
                if (msg.dest_task == TASK_CONTROL_FLOW_COORD) {
                    cfc_start_ack = (msg.ack > 0);
                    if (cfc_start_ack) {
                        uprintf("MASTER: CFC started (GPIO interrupts enabled)\r\n");
                    }
                } else if (msg.dest_task == TASK_SPI_CHANNEL) {
                    spi_start_ack = (msg.ack > 0);
                    if (spi_start_ack) {
                        uprintf("MASTER: SPI channel started\r\n");
                    }
                }
            }
        }
        timeout++;
    }
    
    if (timeout >= 100) {
        uprintf("MASTER: Stage 2 timeout - not all threads responded\r\n");
    } else {
        uprintf("MASTER: Stage 2 complete - CFC and SPI started\r\n");
    }
    uprintf("\r\n");
    
    /* Wait before starting IFC */
    osDelay(200);
    
    /* ======================================== */
    /* Stage 3: Auto-start IFC for streaming   */
    /* ======================================== */
    uprintf("MASTER: Stage 3 - Auto-starting IFC for image streaming\r\n");
    
    send_command(ifc_msg_queue, TASK_IMAGE_FLOW_COORD, CMD_START);
    
    /* Wait for IFC START ACK */
    bool ifc_start_ack = false;
    timeout = 0;
    
    while (!ifc_start_ack && timeout < 100) {
        MSG_T msg;
        if (osMessageQueueGet(master_task_queue, &msg, NULL, 100) == osOK) {
            if (msg.cmd == CMD_START && msg.dest_task == TASK_IMAGE_FLOW_COORD) {
                ifc_start_ack = (msg.ack > 0);
                if (ifc_start_ack) {
                    uprintf("MASTER: IFC started - Image pipeline active\r\n");
                }
            }
        }
        timeout++;
    }
    
    if (timeout >= 100) {
        uprintf("MASTER: Stage 3 timeout - IFC did not respond\r\n");
    } else {
        uprintf("MASTER: Stage 3 complete - Image streaming active\r\n");
    }
    uprintf("\r\n");
    
    uprintf("======================================\r\n");
    uprintf("MASTER: All systems operational\r\n");
    uprintf("MASTER: Image streaming active\r\n");
    uprintf("======================================\r\n\r\n");
    
    /* Master thread can now idle or perform periodic monitoring */
    while (1) {
        MSG_T msg;
        if (osMessageQueueGet(master_task_queue, &msg, NULL, 5000) == osOK) {
            /* Drain master task queue for logging */
            uprintf("MASTER: Received msg src=0x%02X dest=0x%02X cmd=0x%02X param=0x%02X ack=%d\r\n",
                msg.src_task, msg.dest_task, msg.cmd, msg.param, msg.ack);
        }
        /* Could add periodic health checks here */
    }
}

/* USER CODE END Application */

