#include "rpm_iface.h"
#include <stdint.h>

extern int dali_bus(void);
extern void dali_set_bus(int v);
extern unsigned timer(void);
extern void dali_send_backframe(enum ResponseCode code, uint32_t bit_count, uint32_t frame);
extern void send_status(enum ResponseCode code);

enum DaliState
{
	eStateRxIdle,
    eStateRxError,
	eStateRxStart,
    // ToDo
    eStateTxStart,
    eStateTxPreTransition,
	eStateTxSendBit,
    eStateWaitTxReleaseBus,
    eStateWaitTxComplete
};

static enum DaliState sState = eStateRxIdle;
static unsigned sT0;
static unsigned sScheduledT;
static int sBitidx;
static uint32_t sFrame;

#define US2TICK(us) ((us)*200)

#define cDurHalfBit US2TICK(416)
#define cDurTolerance (cDurHalfBit/3)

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
    if(sState != eStateRxIdle){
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
    sState = eStateTxStart;
    sBitidx = bit_count-1;
    sFrame = frame;

    scheduleTimeEvent(cDurHalfBit);
    dali_set_bus(0);
}

void dali_sm_do(void)
{
    switch(sState){
        case eStateRxIdle:
            if(!dali_bus()){
                sState = eStateRxStart;
                sT0 = timer();
                // ToDo
            }   
            break;
        case eStateTxStart:
            if(waitScheduledTime()){
                int dali_rx = dali_bus();
                dali_set_bus(1);
                
                int current_bit = (sFrame >> sBitidx) & 1;
                if(!current_bit){
                    scheduleTimeEvent(2*cDurHalfBit);
                    sState = eStateTxSendBit;
                }
                else {
                    scheduleTimeEvent(cDurHalfBit);
                    sState = eStateTxPreTransition;
                }

                if(!dali_rx){
                    send_status(eDaliTxNotMirrored);
                    sState = eStateRxIdle;
                    return;
                }
            }
            break;
        case eStateTxPreTransition:
            if(waitScheduledTime()){
                int current_bit = (sFrame >> sBitidx) & 1;
                dali_set_bus(!current_bit);
                scheduleTimeEvent(cDurHalfBit);
                sState = eStateTxSendBit;
            }
          break;
        case eStateTxSendBit:
            if(waitScheduledTime()){
                int current_bit = (sFrame >> sBitidx) & 1;
                dali_set_bus(current_bit);
                sBitidx--;
                if(sBitidx < 0){
                    if(current_bit){
                        sState = eStateWaitTxComplete;
                        scheduleTimeEvent(3*cDurHalfBit);
                    }
                    else {
                        sState = eStateWaitTxReleaseBus;
                        scheduleTimeEvent(cDurHalfBit);
                    }
                    return;
                }
                
                int next_bit = (sFrame >> sBitidx) & 1;
                if(next_bit == current_bit){
                    sState = eStateTxPreTransition;
                    scheduleTimeEvent(cDurHalfBit);
                }
                else {
                    sState = eStateTxSendBit;
                    scheduleTimeEvent(2*cDurHalfBit);
                }
            }
            break;
        case eStateWaitTxReleaseBus:
            if(waitScheduledTime()){
                sState = eStateWaitTxComplete;
                dali_set_bus(1);
                scheduleTimeEvent(2*cDurHalfBit);
            }
            break;
        case eStateWaitTxComplete:
            if(waitScheduledTime()){
                sState = eStateRxIdle;
                send_status(eDaliOk);
            }
            break;
        default:
            break;
    }
}
