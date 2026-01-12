#ifndef EXTERNAL_MESSAGE_HANDLER_H
#define EXTERNAL_MESSAGE_HANDLER_H

#include "message.h"

/**
 * Process external message received from peer device
 * 
 * @param ext_msg Pointer to external message in shared buffer
 * @return 1 if message handled and should request next,
 *         2 if response needs to be sent back,
 *         0 if waiting for more processing,
 *         -1 on error
 */
int process_external_msg(MSG_T *ext_msg);

#endif /* EXTERNAL_MESSAGE_HANDLER_H */
