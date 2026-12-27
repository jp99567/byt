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
    eStateRxReceive,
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
static uint32_t sRxBitCount;
static unsigned sRxHighSince;
static int sRxLastBus;
static int sRxBoundaryPending;

#define US2TICK(us) ((us)*200)

#define cDurHalfBit US2TICK(416)
#define cDurTolerance (cDurHalfBit/3)

static void scheduleTimeEvent(unsigned delay)
{
    sScheduledT = timer() + delay;
}

static int waitScheduledTime(void)
{
    return (int32_t)(timer() - sScheduledT) >= 0;
}

static int timeWithinTolerance(unsigned elapsed, unsigned expected)
{
    return elapsed >= expected - cDurTolerance &&
           elapsed <= expected + cDurTolerance;
}

static void enterRxError(enum ResponseCode code)
{
    int bus = dali_bus();

    send_status(code);
    sState = eStateRxError;
    sRxLastBus = bus;
    sRxHighSince = bus ? timer() : 0;
}

static void receiveBit(int value)
{
    if(sRxBitCount == 32){
        enterRxError(eDaliRxError);
        return;
    }

    sFrame = (sFrame << 1) | (value ? 1u : 0u);
    ++sRxBitCount;
}


static int check_and_set_bus(int value)
{
    if(!value){
        // It is expected bus state is high otherwise collison has occurred.
        if(!dali_bus()){
            enterRxError(eDaliTxCollision);
            dali_set_bus(1);
            return 0;
        }
    }
    dali_set_bus(value);
    return 1;
}

static void finishRxFrame(void)
{
    if(sRxBitCount){
        dali_send_backframe(eDaliReceived, sRxBitCount, sFrame);
        sState = eStateRxIdle;
    }
    else{
        enterRxError(eDaliRxError);
    }
}

static void receiveStart(void)
{
    unsigned now = timer();
    int bus = dali_bus();

    if(bus != sRxLastBus){
        unsigned elapsed = now - sT0;
        if(!bus || !timeWithinTolerance(elapsed, cDurHalfBit)){
            enterRxError(eDaliRxError);
            return;
        }

        sRxLastBus = bus;
        sT0 = now;
        sRxHighSince = now;
        sRxBoundaryPending = 0;
        sState = eStateRxReceive;
    }
    else if(now - sT0 > cDurHalfBit + cDurTolerance){
        enterRxError(eDaliRxError);
    }
}

static void receiveFrame(void)
{
    unsigned now = timer();
    int bus = dali_bus();

    if(sRxLastBus && now - sRxHighSince >= 3 * cDurHalfBit){
        finishRxFrame();
        return;
    }

    if(bus != sRxLastBus){
        unsigned elapsed = now - sT0;

        if(sRxBoundaryPending){
            if(!timeWithinTolerance(elapsed, cDurHalfBit)){
                enterRxError(eDaliRxError);
                return;
            }
            sRxBoundaryPending = 0;
            sT0 = now;
            sRxLastBus = bus;
            receiveBit(bus);
            if(sState == eStateRxError){
                return;
            }
        }
        else if(timeWithinTolerance(elapsed, cDurHalfBit)){
            sRxBoundaryPending = 1;
            sT0 = now;
            sRxLastBus = bus;
        }
        else if(timeWithinTolerance(elapsed, 2 * cDurHalfBit)){
            sT0 = now;
            sRxLastBus = bus;
            receiveBit(bus);
            if(sState == eStateRxError){
                return;
            }
        }
        else{
            enterRxError(eDaliRxError);
            return;
        }

        if(bus){
            sRxHighSince = now;
        }
    }

    if(bus && now - sRxHighSince >= 3 * cDurHalfBit){
        finishRxFrame();
        return;
    }

    if(!bus){
        unsigned elapsed = now - sT0;
        unsigned maxInterval = sRxBoundaryPending
            ? cDurHalfBit + cDurTolerance
            : 2 * cDurHalfBit + cDurTolerance;
        if(elapsed > maxInterval){
            enterRxError(eDaliRxError);
        }
    }
}

static void recoverRxError(void)
{
    unsigned now = timer();
    int bus = dali_bus();

    if(bus != sRxLastBus){
        sRxLastBus = bus;
        if(bus){
            sRxHighSince = now;
        }
    }

    if(bus && now - sRxHighSince >= 10 * cDurHalfBit){
        sState = eStateRxIdle;
    }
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
                sFrame = 0;
                sRxBitCount = 0;
                sRxLastBus = 0;
                sRxBoundaryPending = 0;
            }
            break;
        case eStateRxError:
            recoverRxError();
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

                if(dali_rx){
                    send_status(eDaliTxNotMirrored);
                    sState = eStateRxIdle;
                    return;
                }
            }
            break;
        case eStateRxStart:
            receiveStart();
            break;
        case eStateRxReceive:
            receiveFrame();
            break;
        case eStateTxPreTransition:
            if(waitScheduledTime()){
                int current_bit = (sFrame >> sBitidx) & 1;
                if(check_and_set_bus(!current_bit)){
                    scheduleTimeEvent(cDurHalfBit);
                    sState = eStateTxSendBit;
                }
            }
          break;
        case eStateTxSendBit:
            if(waitScheduledTime()){
                int current_bit = (sFrame >> sBitidx) & 1;
                if(!check_and_set_bus(current_bit)){
                    return;
                }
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
                send_status(eDaliTxOk);
            }
            break;
        default:
            break;
    }
}
