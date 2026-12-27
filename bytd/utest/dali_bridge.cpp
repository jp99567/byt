#include <catch2/catch_test_macros.hpp>

#include "DaliBridge.h"

Pru::Pru() = default;
Pru::~Pru() = default;

TEST_CASE("DaliBridge subscribes to PRU DALI events for its lifetime")
{
    boost::asio::io_service io_service;
    auto pru = std::make_shared<Pru>();
    auto& daliEvent = static_cast<event::Event<PruRxMsg::Buf>&>(pru->getDaliEvent());

    CHECK(daliEvent.subsribersCount() == 0);
    {
        DaliBridge bridge(io_service, pru);
        CHECK(daliEvent.subsribersCount() == 1);
        {
            DaliBridge otherBridge(io_service, pru);
            CHECK(daliEvent.subsribersCount() == 2);
            daliEvent.notify({1, 2, 3});
        }
        CHECK(daliEvent.subsribersCount() == 1);
        daliEvent.notify({4});
    }
    CHECK(daliEvent.subsribersCount() == 0);
    daliEvent.notify({5});
}
