#include "rpm_iface.h"
#include <stdint.h>

extern int dali_bus(void);
extern void dali_set_bus(int v);
extern unsigned timer(void);
extern void dali_send_backframe(enum ResponseCode code, uint32_t bit_count, uint32_t frame);
extern void send_status(enum ResponseCode code);

enum OwState
{
	eDaliRxIdle,
	eDaliRxReceiving,
    eDaliTxStart,
	eDaliTxSending,
};

static enum OwState sState = eDaliRxIdle;
static unsigned sT0;
static unsigned sScheduledT;
static int sBitidx;
static uint32_t sFrame;

#define US2TICK(us) ((us)*200)

#define cDurHalfBit US2TICK(416)

static int timeout(unsigned delay)
{
	return (timer() - sT0) > delay;
}

static void scheduleTimeEvent(unsigned delay)
{
    sScheduledT = timer() + delay;
}

static int waitScheduledTime(void)
{
    return (int32_t)(timer() - sScheduledT) >= 0;
}

void dali_transmit(uint32_t bit_count, uint32_t frame)
{
    if(sState != eDaliRxIdle){
        send_status(eDaliBusy);
        return;
    }
    if(!dali_bus()){
        send_status(eDaliLineBusy);
        return;
    }
    if(bit_count == 0 || bit_count > 32){
        send_status(eDaliInternalError);
        return;
    }
    sState = eDaliTxStart;
    sBitidx = bit_count-1;
    sFrame = frame;

    scheduleTimeEvent(cDurHalfBit);
    dali_set_bus(0);
}

void dali_sm_do(void)
{
    switch(sState){
        case eDaliTxStart:
            if(waitScheduledTime()){
                int dali_rx = dali_bus();
                dali_set_bus(1);
                
                int current_bit = (sFrame >> sBitidx) & 1;
                if(current_bit){
                    scheduleTimeEvent(2*cDurHalfBit);
                }
                else {
                    scheduleTimeEvent(cDurHalfBit);
                }

                sState = eDaliTxSending;

                if(!dali_rx){
                    send_status(eDaliTxNotMirrored);
                    sState = eDaliRxIdle;
                    return;
                }
            }
            break;
        case eDaliTxSending:
            if(sBitidx > 0){
                if(waitScheduledTime()){
                    dali_set_bus((sFrame >> (sBitidx - 1)) & 1);
                    sBitidx--;
                    scheduleTimeEvent(cDurSlot);
                }
            } else {
                sState = eDaliRxIdle;
                dali_set_bus(1);
            }
            break;
        default:
            break;
    }
}
