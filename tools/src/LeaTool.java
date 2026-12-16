import android.bluetooth.BluetoothAdapter;
import android.bluetooth.BluetoothDevice;
import android.bluetooth.BluetoothManager;
import android.bluetooth.BluetoothProfile;
import android.content.Context;
import android.os.Looper;
import android.os.ParcelUuid;

import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Small privileged helper for LE Audio on ColorOS. Run as root or the system uid via app_process:
 *
 * <pre>
 *   CLASSPATH=leatool.dex app_process /system/bin LeaTool &lt;command&gt;
 * </pre>
 *
 * Commands:
 * <ul>
 *   <li>{@code list} — bonded devices, LE Audio UUID, profile policies and states</li>
 *   <li>{@code connect <MAC>} — allow LE Audio/CSIP/VCP, forbid BASS and A2DP/HFP, then connect LE Audio</li>
 *   <li>{@code connect-all} — the same for every bonded device with an LE Audio UUID</li>
 *   <li>{@code pair-le <MAC>...} — re-bond earbuds over LE (drops a classic-only bond), refresh UUIDs, forbid A2DP/HFP</li>
 *   <li>{@code classic-off <MAC>} — forbid A2DP/HFP so the earbud accepts the LE link</li>
 *   <li>{@code classic-on <MAC>} — allow A2DP/HFP again</li>
 *   <li>{@code policy <MAC> <profileId> <value>} — raw setConnectionPolicy</li>
 *   <li>{@code vcp-volume <MAC> <0-255> [group]} — raw VCP setDeviceVolume (VCP must be connected)</li>
 * </ul>
 */
public class LeaTool {
    static final int HEADSET = 1;
    static final int A2DP = 2;
    static final int LE_AUDIO = 22;
    static final int VOLUME_CONTROL = 23;
    static final int CSIP_SET_COORDINATOR = 25;
    static final int LE_AUDIO_BROADCAST_ASSISTANT = 29;

    static final int POLICY_FORBIDDEN = 0;
    static final int POLICY_ALLOWED = 100;

    static final ParcelUuid ASCS = ParcelUuid.fromString("0000184e-0000-1000-8000-00805f9b34fb");

    static final int[] LIST_PROFILES = {A2DP, HEADSET, LE_AUDIO, CSIP_SET_COORDINATOR,
            VOLUME_CONTROL, LE_AUDIO_BROADCAST_ASSISTANT};

    private static Context context;
    private static BluetoothAdapter adapter;
    private static final Map<Integer, BluetoothProfile> proxies = new HashMap<>();

    public static void main(String[] args) throws Exception {
        // AdapterService rejects createBond from uid 0; act as the system uid instead.
        if (android.os.Process.myUid() == 0) {
            android.os.Process.class.getMethod("setGid", int.class).invoke(null, 1000);
            android.os.Process.class.getMethod("setUid", int.class).invoke(null, 1000);
        }
        Looper.prepareMainLooper();
        initContext();
        if (adapter == null) {
            System.err.println("Bluetooth adapter unavailable");
            System.exit(2);
        }
        Thread worker = new Thread(() -> {
            int code = 0;
            try {
                code = run(args);
            } catch (Throwable t) {
                t.printStackTrace();
                code = 1;
            }
            System.exit(code);
        }, "leatool");
        worker.start();
        Looper.loop();
    }

    private static void initContext() throws Exception {
        Class<?> atClass = Class.forName("android.app.ActivityThread");
        try {
            Method init = atClass.getDeclaredMethod("initializeMainlineModules");
            init.setAccessible(true);
            init.invoke(null);
        } catch (Throwable ignored) {
            // Older releases register the Bluetooth service manager without this call.
        }
        Object at = atClass.getMethod("systemMain").invoke(null);
        context = (Context) atClass.getMethod("getSystemContext").invoke(at);
        BluetoothManager bm = (BluetoothManager) context.getSystemService(Context.BLUETOOTH_SERVICE);
        adapter = bm != null ? bm.getAdapter() : null;
        if (adapter == null) adapter = BluetoothAdapter.getDefaultAdapter();
    }

    private static int run(String[] args) throws Exception {
        String cmd = args.length > 0 ? args[0] : "list";
        switch (cmd) {
            case "list":
                list();
                return 0;
            case "connect":
                requireArgs(args, 2);
                return connect(device(args[1])) ? 0 : 1;
            case "connect-all":
                return connectAll();
            case "pair-le": {
                requireArgs(args, 2);
                boolean ok = true;
                for (int i = 1; i < args.length; i++) ok &= pairLe(device(args[i]));
                return ok ? 0 : 1;
            }
            case "classic-off":
                requireArgs(args, 2);
                setPolicy(device(args[1]), A2DP, POLICY_FORBIDDEN);
                setPolicy(device(args[1]), HEADSET, POLICY_FORBIDDEN);
                return 0;
            case "classic-on":
                requireArgs(args, 2);
                setPolicy(device(args[1]), A2DP, POLICY_ALLOWED);
                setPolicy(device(args[1]), HEADSET, POLICY_ALLOWED);
                return 0;
            case "policy":
                requireArgs(args, 4);
                return setPolicy(device(args[1]), Integer.parseInt(args[2]),
                        Integer.parseInt(args[3])) ? 0 : 1;
            case "vcp-volume":
                requireArgs(args, 3);
                return setVcpVolume(device(args[1]), Integer.parseInt(args[2]),
                        args.length > 3 && "group".equals(args[3])) ? 0 : 1;
            default:
                System.err.println("unknown command: " + cmd);
                return 2;
        }
    }

    private static void requireArgs(String[] args, int n) {
        if (args.length < n) throw new IllegalArgumentException("missing arguments");
    }

    private static BluetoothDevice device(String mac) {
        return adapter.getRemoteDevice(mac.toUpperCase());
    }

    private static boolean hasLeAudioUuid(BluetoothDevice dev) {
        ParcelUuid[] uuids = dev.getUuids();
        if (uuids == null) return false;
        for (ParcelUuid u : uuids) {
            if (ASCS.equals(u)) return true;
        }
        return false;
    }

    private static void list() throws Exception {
        Set<BluetoothDevice> bonded = adapter.getBondedDevices();
        for (BluetoothDevice dev : bonded) {
            StringBuilder sb = new StringBuilder();
            sb.append(dev.getAddress()).append(' ').append(dev.getName())
                    .append(" type=").append(dev.getType())
                    .append(" leAudioUuid=").append(hasLeAudioUuid(dev));
            for (int profile : LIST_PROFILES) {
                BluetoothProfile p = proxy(profile);
                if (p == null) continue;
                sb.append(" [").append(profileName(profile))
                        .append(" policy=").append(getPolicy(p, dev))
                        .append(" state=").append(p.getConnectionState(dev)).append(']');
            }
            System.out.println(sb);
        }
    }

    private static boolean connect(BluetoothDevice dev) throws Exception {
        if (!hasLeAudioUuid(dev)) {
            System.out.println(dev.getAddress() + ": LE Audio UUID not registered (module patch inactive?)");
            return false;
        }
        // ColorOS crashes com.android.bluetooth when BASS connects to a non-whitelisted device.
        setPolicy(dev, LE_AUDIO_BROADCAST_ASSISTANT, POLICY_FORBIDDEN);
        setPolicy(dev, CSIP_SET_COORDINATOR, POLICY_ALLOWED);
        // LE Audio media volume is absolute: the phone changes loudness only through VCP.
        setPolicy(dev, VOLUME_CONTROL, POLICY_ALLOWED);
        setPolicy(dev, LE_AUDIO, POLICY_ALLOWED);
        // A dual-mode earbud connected over A2DP/HFP refuses the LE link, and ColorOS
        // re-allows those profiles after bonding.
        setPolicy(dev, A2DP, POLICY_FORBIDDEN);
        setPolicy(dev, HEADSET, POLICY_FORBIDDEN);
        BluetoothProfile le = proxy(LE_AUDIO);
        if (le == null) return false;
        if (le.getConnectionState(dev) == BluetoothProfile.STATE_CONNECTED) {
            System.out.println(dev.getAddress() + ": already connected");
            return true;
        }
        Method connect = le.getClass().getMethod("connect", BluetoothDevice.class);
        Object ok = connect.invoke(le, dev);
        System.out.println(dev.getAddress() + ": connect=" + ok);
        for (int i = 0; i < 10; i++) {
            Thread.sleep(1500);
            int state = le.getConnectionState(dev);
            if (state == BluetoothProfile.STATE_CONNECTED) {
                System.out.println(dev.getAddress() + ": connected");
                return true;
            }
        }
        System.out.println(dev.getAddress() + ": state=" + le.getConnectionState(dev)
                + " (if it stays CONNECTING, run classic-off for this earbud)");
        return false;
    }

    private static int connectAll() throws Exception {
        List<BluetoothDevice> targets = new ArrayList<>();
        // ColorOS sets LE Audio policies to 0 by itself after bonding a non-whitelisted device,
        // so the policy says nothing about the user's choice; the LE Audio UUID decides.
        for (BluetoothDevice dev : adapter.getBondedDevices()) {
            if (hasLeAudioUuid(dev)) targets.add(dev);
        }
        if (targets.isEmpty()) {
            System.out.println("no bonded LE Audio device (classic-only bond? run pair-le <MAC>...)");
            return 1;
        }
        boolean any = false;
        for (BluetoothDevice dev : targets) any |= connect(dev);
        return any ? 0 : 1;
    }

    /**
     * Settings may bond a dual-mode earbud over BR/EDR only, leaving no LE Audio services.
     * Re-bond it over LE, refresh its LE UUIDs and forbid A2DP/HFP so it accepts the LE link.
     */
    private static boolean pairLe(BluetoothDevice dev) throws Exception {
        if (dev.getBondState() == BluetoothDevice.BOND_BONDED && hasLeAudioUuid(dev)) {
            System.out.println(dev.getAddress() + ": already bonded with LE Audio");
            return true;
        }
        if (dev.getBondState() != BluetoothDevice.BOND_NONE) {
            BluetoothDevice.class.getMethod("removeBond").invoke(dev);
            for (int i = 0; i < 20 && dev.getBondState() != BluetoothDevice.BOND_NONE; i++) Thread.sleep(500);
            System.out.println(dev.getAddress() + ": removed classic bond");
            Thread.sleep(1000);
        }
        Object started = BluetoothDevice.class.getMethod("createBond", int.class)
                .invoke(dev, BluetoothDevice.TRANSPORT_LE);
        System.out.println(dev.getAddress() + ": createBond(LE)=" + started
                + " (confirm the pairing dialog if one appears)");
        for (int i = 0; i < 60 && dev.getBondState() != BluetoothDevice.BOND_BONDED; i++) Thread.sleep(500);
        if (dev.getBondState() != BluetoothDevice.BOND_BONDED) {
            System.out.println(dev.getAddress() + ": LE bond failed (put the earbuds in pairing mode and retry)");
            return false;
        }
        BluetoothDevice.class.getMethod("fetchUuidsWithSdp", int.class).invoke(dev, BluetoothDevice.TRANSPORT_LE);
        for (int i = 0; i < 30 && !hasLeAudioUuid(dev); i++) Thread.sleep(500);
        if (!hasLeAudioUuid(dev)) {
            System.out.println(dev.getAddress() + ": bonded but no LE Audio UUID (is the gatt-filter patch applied?)");
            return false;
        }
        setPolicy(dev, A2DP, POLICY_FORBIDDEN);
        setPolicy(dev, HEADSET, POLICY_FORBIDDEN);
        System.out.println(dev.getAddress() + ": bonded over LE with LE Audio");
        return true;
    }

    private static boolean setVcpVolume(BluetoothDevice dev, int volume, boolean group) throws Exception {
        BluetoothProfile vc = proxy(VOLUME_CONTROL);
        if (vc == null) return false;
        if (vc.getConnectionState(dev) != BluetoothProfile.STATE_CONNECTED) {
            System.out.println(dev.getAddress() + ": VCP not connected");
            return false;
        }
        Method m = vc.getClass().getMethod("setDeviceVolume", BluetoothDevice.class, int.class, boolean.class);
        m.invoke(vc, dev, Math.max(0, Math.min(255, volume)), group);
        System.out.println(dev.getAddress() + ": VCP volume -> " + volume + (group ? " (group)" : ""));
        return true;
    }

    private static boolean setPolicy(BluetoothDevice dev, int profile, int value) throws Exception {
        BluetoothProfile p = proxy(profile);
        if (p == null) return false;
        Method m = p.getClass().getMethod("setConnectionPolicy", BluetoothDevice.class, int.class);
        Object ok = m.invoke(p, dev, value);
        System.out.println(dev.getAddress() + ": " + profileName(profile) + " policy=" + value + " -> " + ok);
        return Boolean.TRUE.equals(ok);
    }

    private static int getPolicy(BluetoothProfile p, BluetoothDevice dev) {
        try {
            Method m = p.getClass().getMethod("getConnectionPolicy", BluetoothDevice.class);
            return (Integer) m.invoke(p, dev);
        } catch (Throwable t) {
            return Integer.MIN_VALUE;
        }
    }

    private static BluetoothProfile proxy(int profile) throws InterruptedException {
        synchronized (proxies) {
            if (proxies.containsKey(profile)) return proxies.get(profile);
        }
        CountDownLatch latch = new CountDownLatch(1);
        BluetoothProfile[] holder = new BluetoothProfile[1];
        boolean requested = adapter.getProfileProxy(context, new BluetoothProfile.ServiceListener() {
            @Override
            public void onServiceConnected(int p, BluetoothProfile proxy) {
                holder[0] = proxy;
                latch.countDown();
            }

            @Override
            public void onServiceDisconnected(int p) {
            }
        }, profile);
        if (requested) latch.await(5, TimeUnit.SECONDS);
        if (holder[0] == null) System.out.println(profileName(profile) + ": proxy unavailable");
        synchronized (proxies) {
            proxies.put(profile, holder[0]);
        }
        return holder[0];
    }

    private static String profileName(int profile) {
        switch (profile) {
            case HEADSET: return "HFP";
            case A2DP: return "A2DP";
            case LE_AUDIO: return "LE_AUDIO";
            case VOLUME_CONTROL: return "VCP";
            case CSIP_SET_COORDINATOR: return "CSIP";
            case LE_AUDIO_BROADCAST_ASSISTANT: return "BASS";
            default: return "P" + profile;
        }
    }
}
