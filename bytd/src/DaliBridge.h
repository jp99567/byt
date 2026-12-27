#pragma once

#include "Pru.h"
#include <boost/asio/io_service.hpp>
#include "Event.h"
#include <string>

class DaliBridge {
public:
    DaliBridge(boost::asio::io_service& io_service, std::shared_ptr<Pru> pru,
               const std::string& socketPath = "/run/dali.sock");
    ~DaliBridge() = default;
private:
    struct State;
    void onDaliMsg(PruRxMsg::Buf);
    std::shared_ptr<State> state;
    event::IObserverConnectionHandler pruSubscribtionHandler;
};
