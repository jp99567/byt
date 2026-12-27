#pragma once

#include "Pru.h"
#include <boost/asio/io_service.hpp>
#include "Event.h"

class DaliBridge {
public:
    DaliBridge(boost::asio::io_service& io_service, std::shared_ptr<Pru> pru);
    ~DaliBridge();
private:
    void onDaliMsg(PruRxMsg::Buf);
    event::IObserverConnectionHandler pruSubscribtionHandler;
    boost::asio::io_service& io_service;
    std::shared_ptr<Pru> pru;
};
