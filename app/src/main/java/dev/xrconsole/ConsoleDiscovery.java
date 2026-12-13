package dev.xrconsole;

import android.util.Log;

import java.io.IOException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.InterfaceAddress;
import java.net.NetworkInterface;
import java.net.SocketTimeoutException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Set;

/**
 * Finds PS5 consoles on the LAN with the Remote Play discovery protocol (same packets as
 * libchiaki's discovery.c): broadcast "SRCH" to UDP 9302 and parse the HTTP-like replies;
 * 200 = ready, 620 = standby.
 */
final class ConsoleDiscovery {
    private static final String TAG = "XRConsole";
    private static final int PS5_PORT = 9302;
    private static final int LOCAL_PORT_MIN = 9303;
    private static final int LOCAL_PORT_MAX = 9319;
    private static final byte[] SEARCH_PACKET =
            "SRCH * HTTP/1.1\ndevice-discovery-protocol-version:00030010\n\0".getBytes(StandardCharsets.US_ASCII);

    static final class Console {
        final String ip;
        final String name;
        final String hostId;
        final boolean ready;

        Console(String ip, String name, String hostId, boolean ready) {
            this.ip = ip;
            this.name = name;
            this.hostId = hostId;
            this.ready = ready;
        }
    }

    interface Listener {
        void onConsole(Console console);  // called on the discovery thread
    }

    private volatile boolean running;
    private Thread thread;
    private DatagramSocket socket;

    void start(Listener listener) {
        stop();
        running = true;
        thread = new Thread(() -> run(listener), "ps5-discovery");
        thread.start();
    }

    void stop() {
        running = false;
        if (socket != null) socket.close();
        if (thread != null) {
            try {
                thread.join(1000);
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            }
        }
        thread = null;
        socket = null;
    }

    private void run(Listener listener) {
        try {
            socket = openSocket();
            socket.setBroadcast(true);
            socket.setSoTimeout(500);
            byte[] buf = new byte[2048];
            long nextSearch = 0;
            while (running) {
                long now = System.currentTimeMillis();
                if (now >= nextSearch) {
                    for (InetAddress addr : broadcastAddresses()) {
                        try {
                            socket.send(new DatagramPacket(SEARCH_PACKET, SEARCH_PACKET.length, addr, PS5_PORT));
                        } catch (IOException e) {
                            Log.w(TAG, "discovery send to " + addr + " failed: " + e);
                        }
                    }
                    nextSearch = now + 2000;
                }
                DatagramPacket packet = new DatagramPacket(buf, buf.length);
                try {
                    socket.receive(packet);
                } catch (SocketTimeoutException e) {
                    continue;
                }
                Console console = parse(packet);
                if (console != null) listener.onConsole(console);
            }
        } catch (IOException e) {
            if (running) Log.e(TAG, "discovery failed", e);
        } finally {
            if (socket != null) socket.close();
        }
    }

    private static DatagramSocket openSocket() throws IOException {
        for (int port = LOCAL_PORT_MIN; port <= LOCAL_PORT_MAX; port++) {
            try {
                DatagramSocket s = new DatagramSocket(null);
                s.setReuseAddress(true);
                s.bind(new InetSocketAddress(port));
                return s;
            } catch (IOException ignored) {
                // port in use, try the next one
            }
        }
        return new DatagramSocket();
    }

    private static List<InetAddress> broadcastAddresses() {
        Set<InetAddress> out = new LinkedHashSet<>();
        try {
            for (NetworkInterface nif : Collections.list(NetworkInterface.getNetworkInterfaces())) {
                if (!nif.isUp() || nif.isLoopback()) continue;
                for (InterfaceAddress ia : nif.getInterfaceAddresses()) {
                    if (ia.getAddress() instanceof Inet4Address && ia.getBroadcast() != null) {
                        out.add(ia.getBroadcast());
                    }
                }
            }
            out.add(InetAddress.getByName("255.255.255.255"));
        } catch (IOException e) {
            Log.w(TAG, "listing interfaces failed: " + e);
        }
        return new ArrayList<>(out);
    }

    private static Console parse(DatagramPacket packet) {
        String text = new String(packet.getData(), 0, packet.getLength(), StandardCharsets.UTF_8);
        String[] lines = text.split("\n");
        if (lines.length == 0 || !lines[0].startsWith("HTTP/1.1 ")) return null;
        String[] status = lines[0].split(" ");
        boolean ready = status.length > 1 && status[1].equals("200");
        String name = null, type = null, id = null;
        for (int i = 1; i < lines.length; i++) {
            int colon = lines[i].indexOf(':');
            if (colon <= 0) continue;
            String key = lines[i].substring(0, colon).trim();
            String value = lines[i].substring(colon + 1).trim().replace("\0", "");
            switch (key) {
                case "host-name": name = value; break;
                case "host-type": type = value; break;
                case "host-id": id = value; break;
                default: break;
            }
        }
        if (type != null && !type.equalsIgnoreCase("PS5")) return null;  // the client only does PS5
        String ip = packet.getAddress().getHostAddress();
        return new Console(ip, name != null ? name : "PS5", id != null ? id : ip, ready);
    }
}
