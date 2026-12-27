another home automation project

### DALI socket

`bytd` serves the [dalibb](https://github.com/jp99567/dalibb) client on
`/run/dali.sock` using Unix `SOCK_SEQPACKET`. The socket is owned by the
service user and group and has mode `0660`; start the service with a
restrictive umask (for example `0007`) to avoid a permission window during
creation. Only one client may be connected. DALI records are logged at debug
level, including PRU events received with no client.

The bridge permits one outstanding transmit. If its client disconnects, new
clients are rejected until the PRU returns the terminal status. If the PRU
never returns a status, or a PRU write fails, restart the service after
investigating the PRU.
The socket is removed on clean shutdown. After an unclean shutdown, remove a
stale `/run/dali.sock` before restarting; the bridge does not replace existing
paths.