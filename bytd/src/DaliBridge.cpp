#include "DaliBridge.h"

DaliBridge::DaliBridge(boost::asio::io_service &io_service, std::shared_ptr<Pru> pru)
    :io_service(io_service)
    ,pru(std::move(pru))
{
    pruSubscribtionHandler = this->pru->getDaliEvent()
                                 .subscribe(event::subscr(this, &DaliBridge::onDaliMsg))
                                 ->makeScopedDestructor();
}

void DaliBridge::onDaliMsg(PruRxMsg::Buf)
{
//ToDo
}
