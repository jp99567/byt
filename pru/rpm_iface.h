
#pragma once
#include <stdint.h>

#ifdef __cplusplus
namespace pru {
#endif

enum ResponseCode {
    eRspError,
    eOwPresenceOk,
    eOwBusFailure0,
    eOwBusFailure1,
    eOwNoPresence,
    eOwBusFailureTimeout,
    eOwReadBitsOk,
    eOwReadBitsFailure,
    eOwWriteBitsOk,
    eOwWriteBitsFailure,
	eOwSearchResult0,
	eOwSearchResult1,
	eOwSearchResult11,
	eOwSearchResult00,
	eOtNoResponse,
	eOtFrameError,
	eOtBusError,
	eOtOk,
    eDaliTxOk, // transmitted successfully
    eDaliTxCollision, // collision occurred during DALI transmission
    eDaliInternalError, // internal error - message from controller is invalid
    eDaliBusy, // controller is busy by other transfer and cannot transmit
    eDaliLineBusy, // DALI line is low (busy) - possible collision
    eDaliReceived, // received a DALI frame successfully and payload is carried in the message
    eDaliRxError, // error occurred during DALI frame reception - possible collision or invalid frame
    eDaliTxNotMirrored, // transmitted but not mirrored on the bus - possible hw issue
};

enum Commands
{
    eCmdHalt,
    eCmdOwInit,
    eCmdOwSearchDir0,
	eCmdOwSearchDir1,
    eCmdOwWrite,
    eCmdOwRead,
    eCmdOwWritePower,
    eCmdOtTransmit,
    eCmdDaliTransmit // command to transmit a DALI frame, payload has to be carried in the message
};

// DALI payload
struct DaliPayload {
    uint32_t bit_count; // number of bits in the DALI frame without start bit=1
    uint32_t frame; // DALI frame payload - LSB bit is bit0
};

#ifdef __cplusplus
}
#endif
