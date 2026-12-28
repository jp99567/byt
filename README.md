another home automation project

### DALI socket

`bytd` serves the [dalibb](https://github.com/jp99567/dalibb) client on
`/run/dali.sock` using Unix `SOCK_SEQPACKET`. The socket is owned by the
service user and group and has mode `0660`; start the service with a
restrictive umask (for example `0007`) to avoid a permission window during
creation. Only one client may be connected. DALI records are logged at debug
level, including PRU events received with no client.

The bridge forwards valid commands without tracking outstanding transmits.
After a disconnect, a new client may receive events from earlier activity and
must handle them appropriately. A PRU write failure disconnects the client.
The socket is removed on clean shutdown. After an unclean shutdown, remove a
stale `/run/dali.sock` before restarting; the bridge does not replace existing
paths.