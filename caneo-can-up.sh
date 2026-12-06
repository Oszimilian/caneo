#!/usr/bin/env bash
#
# Bringt die realen CAN-Interfaces idempotent hoch, BEVOR caneo startet.
# Wird vom Service als root aufgerufen (ExecStartPre=+ ...), damit caneo
# selbst kein "sudo ip link" mehr braucht. Auch von Hand nutzbar:
#     sudo ./caneo-can-up.sh
#
# Einstellungen (Defaults unten) koennen in /etc/default/caneo-can oder als
# Umgebungsvariablen gesetzt werden:
#     CAN_IFACES="can0 can1"     Interfaces
#     CAN_BITRATE=1000000        Arbitrierungs-Bitrate (bit/s)
#     CAN_DBITRATE=5000000       CAN-FD-Datenphase (bit/s); leer = klassisches CAN (kein "fd on")
#     CAN_DBITRATE_can1=""       pro Interface ueberschreibbar (auch CAN_BITRATE_<if>)
#
# Muss zum Baudrate-Block in caneo.yaml passen (baudrate / fd / data_baudrate).
# Ein Interface, das schon "up" ist, aber eine andere Bitrate oder einen anderen
# FD-Modus hat, wird neu konfiguriert.
set -u

[[ -r /etc/default/caneo-can ]] && . /etc/default/caneo-can

CAN_IFACES="${CAN_IFACES:-can0 can1}"
CAN_BITRATE="${CAN_BITRATE:-1000000}"
CAN_DBITRATE="${CAN_DBITRATE-5000000}"   # "-" statt ":-": explizit leer = klassisches CAN

for IF in ${CAN_IFACES}; do
    if [[ ! -d "/sys/class/net/${IF}" ]]; then
        echo "caneo-can-up: ${IF} existiert nicht, ueberspringe"
        continue
    fi

    var="CAN_BITRATE_${IF}";  BITRATE="${!var:-${CAN_BITRATE}}"
    var="CAN_DBITRATE_${IF}"; DBITRATE="${!var-${CAN_DBITRATE}}"

    # aktueller Zustand: operstate, MTU (72 = CAN FD), Bitraten aus "ip -details"
    state="$(cat "/sys/class/net/${IF}/operstate" 2>/dev/null || echo unknown)"
    mtu="$(cat "/sys/class/net/${IF}/mtu" 2>/dev/null || echo 0)"
    details="$(ip -details link show "${IF}" 2>/dev/null)"
    cur_bitrate="$(sed -n 's/.*[[:space:]]bitrate \([0-9]*\).*/\1/p' <<<"${details}" | head -n1)"
    cur_dbitrate="$(sed -n 's/.*[[:space:]]dbitrate \([0-9]*\).*/\1/p' <<<"${details}" | head -n1)"

    if [[ -n "${DBITRATE}" ]]; then
        want="bitrate ${BITRATE}, CAN FD dbitrate ${DBITRATE}"
        ok=$([[ "${mtu}" == 72 && "${cur_bitrate}" == "${BITRATE}" && "${cur_dbitrate}" == "${DBITRATE}" ]] && echo 1)
    else
        want="bitrate ${BITRATE}, klassisches CAN"
        ok=$([[ "${mtu}" != 72 && "${cur_bitrate}" == "${BITRATE}" ]] && echo 1)
    fi

    if [[ "${state}" == "up" && -n "${ok}" ]]; then
        echo "caneo-can-up: ${IF} ist bereits up (${want})"
        continue
    fi

    echo "caneo-can-up: konfiguriere ${IF} (${want}) und bringe es up"
    ip link set "${IF}" down 2>/dev/null || true
    if [[ -n "${DBITRATE}" ]]; then
        ip link set "${IF}" type can bitrate "${BITRATE}" dbitrate "${DBITRATE}" fd on
    else
        ip link set "${IF}" type can bitrate "${BITRATE}" fd off 2>/dev/null \
            || ip link set "${IF}" type can bitrate "${BITRATE}"
    fi
    ip link set "${IF}" up
done

exit 0
