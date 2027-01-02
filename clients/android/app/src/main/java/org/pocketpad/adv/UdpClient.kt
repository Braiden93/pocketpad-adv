package org.pocketpad.adv

import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.SocketTimeoutException
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Low-latency UDP fast-path client (port 5050, IP_TOS 0xC0 WMM Voice).
 * Eliminates TCP head-of-line blocking on congested 2.4 GHz Wi-Fi.
 */
class UdpClient(
    private val onConnected: () -> Unit,
    private val onDisconnected: (String) -> Unit,
    private val onStatusFrame: (usbOk: Boolean, leds: Int, rumbleLarge: Int, rumbleSmall: Int, pingToken: Int?) -> Unit
) {
    private val running = AtomicBoolean(false)
    @Volatile private var sock: DatagramSocket? = null
    @Volatile private var remoteAddr: InetAddress? = null
    @Volatile private var remotePort: Int = 5050
    @Volatile var isConnected: Boolean = false
        private set

    private var rxThread: Thread? = null

    fun start(host: String, port: Int = 5050) {
        stop()
        running.set(true)
        remotePort = port
        rxThread = Thread({
            try {
                val addr = InetAddress.getByName(host)
                val ds = DatagramSocket()
                try {
                    // DSCP CS6 -> WMM Voice (AC_VO)
                    ds.trafficClass = 0xC0
                } catch (_: Exception) {
                }
                ds.soTimeout = 500
                remoteAddr = addr
                sock = ds
                isConnected = true
                onConnected()

                val buf = ByteArray(128)
                val pkt = DatagramPacket(buf, buf.size)
                while (running.get()) {
                    try {
                        ds.receive(pkt)
                        val n = pkt.length
                        if (n >= 4 && buf[0].toInt() == 0x44) {
                            val usbOk = (buf[1].toInt() and 1) != 0
                            val leds = buf[2].toInt() and 0x0F
                            val rumbleLarge = buf[3].toInt() and 0xFF
                            val rumbleSmall = if (n >= 5) buf[4].toInt() and 0xFF else 0
                            val tok = if (n >= 9) {
                                (buf[5].toInt() and 0xFF) or
                                    ((buf[6].toInt() and 0xFF) shl 8) or
                                    ((buf[7].toInt() and 0xFF) shl 16) or
                                    ((buf[8].toInt() and 0xFF) shl 24)
                            } else null
                            onStatusFrame(usbOk, leds, rumbleLarge, rumbleSmall, tok)
                        }
                    } catch (_: SocketTimeoutException) {
                        // Loop check
                    }
                }
            } catch (e: Exception) {
                if (running.get()) {
                    onDisconnected(e.message ?: "UDP error")
                }
            } finally {
                isConnected = false
                try { sock?.close() } catch (_: Exception) {}
                sock = null
            }
        }, "PocketPad-UDP").apply {
            isDaemon = true
            start()
        }
    }

    fun stop() {
        running.set(false)
        isConnected = false
        val ds = sock
        val addr = remoteAddr
        if (ds != null && addr != null) {
            try {
                val bye = byteArrayOf(0x55)
                ds.send(DatagramPacket(bye, 1, addr, remotePort))
            } catch (_: Exception) {
            }
        }
        try { ds?.close() } catch (_: Exception) {}
        sock = null
        rxThread?.interrupt()
        rxThread = null
    }

    fun sendBinary(payload: ByteArray): Boolean {
        val ds = sock ?: return false
        val addr = remoteAddr ?: return false
        return try {
            ds.send(DatagramPacket(payload, payload.size, addr, remotePort))
            true
        } catch (_: Exception) {
            false
        }
    }
}
