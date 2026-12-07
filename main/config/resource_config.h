#ifndef HC_RESOURCE_CONFIG_H
#define HC_RESOURCE_CONFIG_H

/* APPROVED capacities; no queues, buffers, stacks or descriptors allocated. */
#define HC_COMMAND_FIFO_LENGTH              16U
#define HC_RENDER_MAILBOX_LENGTH            1U
#define HC_LED_MAX_IN_FLIGHT_TRANSACTIONS   1U

/* Single authoritative DMA-buffer-count definition. Explicit configuration
 * may select 1; default is 2. Allocation failure must never cause fallback.
 */
#ifndef HC_LED_DMA_BUFFER_COUNT
#define HC_LED_DMA_BUFFER_COUNT 2U
#endif

_Static_assert(HC_COMMAND_FIFO_LENGTH == 16U, "Command FIFO capacity must be 16");
_Static_assert(HC_RENDER_MAILBOX_LENGTH == 1U, "Render mailbox must hold one state");
_Static_assert(HC_LED_MAX_IN_FLIGHT_TRANSACTIONS == 1U,
               "Only one LED SPI transaction may be in flight");
_Static_assert(HC_LED_DMA_BUFFER_COUNT == 1U || HC_LED_DMA_BUFFER_COUNT == 2U,
               "Select single or double DMA buffering explicitly");

#endif
