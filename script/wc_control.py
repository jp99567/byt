#!/usr/bin/python

import paho.mqtt.client as mqtt
from datetime import datetime, timedelta
from time import sleep

mqttc = mqtt.Client()

tnow = datetime.now()

class Msg:
    def __init__(self):
        self.t_On = datetime.now()
        self.pirState = False
        self.svetloOn = False
        self.timeout = timedelta(seconds=60)

    def onNewMessage(self, client, userdata, message):
        msgstr = message.payload.decode()
        print(f"cbk {datetime.now()} - {msgstr} {message.topic}")
        if message.topic == topic_pirWC:
            try:
                self.pirState = bool(int(msgstr))
                if self.pirState:
                    self.t_On = datetime.now()
                    if not recvMsg.svetloOn:
                        mqttc.publish(topic_svetlo, "1", retain=True)
            finally:
                pass
        elif message.topic == topic_svetlo:
            try:
                self.svetloOn = bool(int(msgstr))
                if self.svetloOn:
                    self.t_On = datetime.now()
                    if not self.pirState:
                        self.timeout = timedelta(minutes=15)
                else:
                    self.timeout = timedelta(seconds=60)
            finally:
                pass
        print(f"checkEvent   {self.pirState=:<10} {self.t_On} {self.svetloOn=:<10} {self.timeout=}")

recvMsg = Msg()

topic_svetlo = 'rb/ctrl/dev/SvetloWc'
topic_pirWC = 'rb/stat/pirWC'

def on_connect(client, userdata, flags, rc):
    if rc != 0:
        print(f"MQTT connection refused: {rc}")
        return

    print("MQTT connected")
    for topic in (topic_pirWC, topic_svetlo):
        result, _ = client.subscribe(topic)
        if result != mqtt.MQTT_ERR_SUCCESS:
            print(f"MQTT subscription failed for {topic}: {result}")

def on_connect_fail(client, userdata):
    print("MQTT connection failed; retrying")

mqttc.on_connect = on_connect
mqttc.on_connect_fail = on_connect_fail
mqttc.on_message = recvMsg.onNewMessage
mqttc.reconnect_delay_set(min_delay=10, max_delay=120)
mqttc.connect_async("172.16.53.1")
mqttc.loop_start()

while True:
    sleep(5)
    tnow = datetime.now()

    if not recvMsg.pirState:
        if recvMsg.svetloOn:
            t_switchOFF = recvMsg.t_On + recvMsg.timeout
            if tnow > t_switchOFF:
                mqttc.publish(topic_svetlo, "0", retain=True)
                print(f"checkTimeout {tnow} {recvMsg.pirState=} {recvMsg.t_On} {recvMsg.svetloOn=} {recvMsg.timeout=}")
