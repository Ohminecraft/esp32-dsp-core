/**
 * @file chain_cmd.h
 * @brief Protocol for editing the order of the main effects chain from the control app (nothing else may change it).
 *
 *  app -> device  CMD_SET_CHAIN_ORDER (module SYSTEM)  payload = module IDs of the MOVABLE slots in the new order
 *                 (a permutation of what the device reports; anything else is rejected with ack status 1).
 *  app -> device  CMD_GET_CHAIN_ORDER (module SYSTEM)  no payload, device answers CMD_REPORT_CHAIN_ORDER
 *  device -> app  CMD_REPORT_CHAIN_ORDER (module SYSTEM) payload = [headLocked][tailLocked][module IDs of the WHOLE
 *                 main chain in processing order]. The first `headLocked` and the last `tailLocked` modules cannot move.
 *                 Also sent inside every GET_ALL_STATE dump.
 *
 * The order is a view of the effect graph (graph_cmd.h) and exists only while that is two plain chains with every module
 * in them. Otherwise the report is [0][0] without IDs and CMD_SET_CHAIN_ORDER is refused.
 * It is stored per preset (NVS key "order" next to "blob"/"sub") for firmware that has no graph.
 * The enable mask is keyed by module ID, so reordering never changes its bits.
 */
#ifndef CHAIN_CMD_H
#define CHAIN_CMD_H

#ifndef CMD_SET_CHAIN_ORDER
#define CMD_SET_CHAIN_ORDER     0x53
#endif
#ifndef CMD_GET_CHAIN_ORDER
#define CMD_GET_CHAIN_ORDER     0x54
#endif
#ifndef CMD_REPORT_CHAIN_ORDER
#define CMD_REPORT_CHAIN_ORDER  0x55
#endif

#endif
