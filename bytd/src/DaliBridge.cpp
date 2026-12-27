#include "DaliBridge.h"

DaliBridge::DaliBridge(boost::asio::io_service &io_service, std::shared_ptr<Pru> pru)
    :io_service(io_service)
    ,pru(std::move(pru))
{
    //pruSubscribtionHandler = pru->getDaliEvent().subscribe(event::subscr(ToDo));
}

DaliBridge::~DaliBridge()
{
}

void DaliBridge::onDaliMsg(PruRxMsg::Buf)
{
//ToDo
}
