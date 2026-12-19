/*
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 Md. Abdullah Al Mamun <HackerShohag@outlook.com>
 */
package org.raven.aoadisplay;

import android.app.Activity;
import android.app.PendingIntent;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.graphics.Color;
import android.hardware.usb.UsbAccessory;
import android.hardware.usb.UsbManager;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.util.DisplayMetrics;
import android.util.Log;
import android.view.Gravity;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.view.WindowManager;
import android.widget.FrameLayout;
import android.widget.TextView;

/**
 * Fullscreen sink for the evdi-aoa-display host daemon: reads H.264 access
 * units from the USB accessory and renders them with the hardware decoder.
 */
public class MainActivity extends Activity implements SurfaceHolder.Callback, Session.Listener {
    static final String TAG = "AOADisplay";
    static final String MANUFACTURER = "Shohag";
    static final String MODEL = "ArchUSBDisplay";
    private static final String ACTION_PERMISSION = "org.raven.aoadisplay.USB_PERMISSION";

    private final Handler ui = new Handler(Looper.getMainLooper());
    private UsbManager usb;
    private TextView status;
    private SurfaceView view;
    private Surface surface;
    private boolean resumed;
    private boolean userLeaving;
    private boolean permissionAsked;
    private int openRetries;
    private Session session;

    private final BroadcastReceiver receiver = new BroadcastReceiver() {
        @Override
        public void onReceive(Context ctx, Intent intent) {
            String action = intent.getAction();
            if (UsbManager.ACTION_USB_ACCESSORY_DETACHED.equals(action)) {
                stopSession(Session.BYE_NONE);
                finishAndRemoveTask();
            } else if (ACTION_PERMISSION.equals(action)) {
                if (intent.getBooleanExtra(UsbManager.EXTRA_PERMISSION_GRANTED, false)) {
                    maybeStart();
                } else {
                    showStatus("USB permission denied.\nReconnect the cable to try again.");
                }
            }
        }
    };

    private final Runnable retry = new Runnable() {
        @Override
        public void run() { maybeStart(); }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        usb = (UsbManager) getSystemService(Context.USB_SERVICE);
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON
                | WindowManager.LayoutParams.FLAG_SHOW_WHEN_LOCKED
                | WindowManager.LayoutParams.FLAG_TURN_SCREEN_ON
                | WindowManager.LayoutParams.FLAG_DISMISS_KEYGUARD
                | WindowManager.LayoutParams.FLAG_FULLSCREEN);
        if (Build.VERSION.SDK_INT >= 27) {
            // the window flags above are ignored for these on newer Android
            setShowWhenLocked(true);
            setTurnScreenOn(true);
        }

        FrameLayout root = new FrameLayout(this);
        root.setBackgroundColor(Color.BLACK);
        view = new SurfaceView(this);
        view.getHolder().addCallback(this);
        root.addView(view, new FrameLayout.LayoutParams(-1, -1, Gravity.CENTER));
        status = new TextView(this);
        status.setTextColor(0xFFBBBBBB);
        status.setTextSize(18);
        status.setGravity(Gravity.CENTER);
        root.addView(status, new FrameLayout.LayoutParams(-1, -1));
        setContentView(root);
        showStatus("USB Display\nWaiting for the computer…");

        IntentFilter f = new IntentFilter(UsbManager.ACTION_USB_ACCESSORY_DETACHED);
        f.addAction(ACTION_PERMISSION);
        if (Build.VERSION.SDK_INT >= 33) {
            // our own permission PendingIntent and system broadcasts still arrive
            registerReceiver(receiver, f, Context.RECEIVER_NOT_EXPORTED);
        } else {
            registerReceiver(receiver, f);
        }
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        permissionAsked = false;
        maybeStart();
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        userLeaving = false;
        hideSystemUi();
        maybeStart();
    }

    /** Home, Recents or another app picked by the user; not called for an
     *  incoming call or the screen turning off. */
    @Override
    protected void onUserLeaveHint() {
        super.onUserLeaveHint();
        userLeaving = true;
    }

    @Override
    protected void onPause() {
        resumed = false;
        // Closed or left by the user: the PC gives the phone back to normal
        // USB (file transfer, tethering). Otherwise it waits for us.
        stopSession(byeReason());
        super.onPause();
    }

    private int byeReason() {
        return isFinishing() || userLeaving ? Session.BYE_LEFT : Session.BYE_PAUSED;
    }

    @Override
    protected void onDestroy() {
        stopSession(Session.BYE_NONE);
        unregisterReceiver(receiver);
        super.onDestroy();
        if (isFinishing()) {
            // Some f_accessory drivers never wake a pending read() when the
            // cable is pulled; that thread would keep /dev/usb_accessory open
            // and Android could not start the next accessory session. Ending
            // the process is the only way to release it.
            android.os.Process.killProcess(android.os.Process.myPid());
        }
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if (hasFocus) hideSystemUi();
    }

    private void hideSystemUi() {
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        surface = holder.getSurface();
        maybeStart();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {}

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        stopSession(byeReason());
        surface = null;
    }

    private UsbAccessory findAccessory() {
        UsbAccessory[] list = usb.getAccessoryList();
        if (list == null) return null;
        for (UsbAccessory a : list) {
            if (MANUFACTURER.equals(a.getManufacturer()) && MODEL.equals(a.getModel())) return a;
        }
        return null;
    }

    private void maybeStart() {
        ui.removeCallbacks(retry);
        if (!resumed || surface == null || session != null) return;

        UsbAccessory acc = findAccessory();
        if (acc == null) {
            showStatus("USB Display\nWaiting for the computer…\n\n"
                    + "Already connected? Unplug the cable and plug it back in.");
            return;
        }
        if (!usb.hasPermission(acc)) {
            if (!permissionAsked) {
                permissionAsked = true;
                // mutable (the system adds the result extras), so it must be explicit
                Intent i = new Intent(ACTION_PERMISSION).setPackage(getPackageName());
                int flags = Build.VERSION.SDK_INT >= 31 ? PendingIntent.FLAG_MUTABLE : 0;
                usb.requestPermission(acc, PendingIntent.getBroadcast(this, 0, i, flags));
            }
            return;
        }
        ParcelFileDescriptor pfd = null;
        try {
            pfd = usb.openAccessory(acc);
        } catch (Exception e) {
            Log.w(TAG, "openAccessory", e);
        }
        if (pfd == null) {
            // The previous session may still be releasing the accessory.
            if (openRetries++ < 20) ui.postDelayed(retry, 250);
            else showStatus("Cannot open the USB accessory.\nReconnect the cable.");
            return;
        }
        openRetries = 0;
        showStatus("USB Display\nConnected — waiting for video…");

        DisplayMetrics dm = new DisplayMetrics();
        getWindowManager().getDefaultDisplay().getRealMetrics(dm);
        int w = Math.max(dm.widthPixels, dm.heightPixels), h = Math.min(dm.widthPixels, dm.heightPixels);
        session = new Session(pfd, surface, this, w, h,
                Math.round(dm.xdpi), Math.round(dm.ydpi), deviceName(), description(), DisplayModes.forPanel(w, h));
        session.start();
    }

    /** The codename (lancelot, OnePlus6, ...): short, unique per model, shown
     *  on the PC as monitor "EVD lancelot" and sound output "lancelot speaker". */
    private static String deviceName() {
        String n = Build.DEVICE;
        if (n == null || n.isEmpty()) n = Build.MODEL;
        return n.length() > 13 ? n.substring(0, 13) : n; // EDID name limit
    }

    /** Readable name for the PC's sound settings, e.g. "Xiaomi Redmi 9 (lancelot)":
     *  the phone's "Device name" setting, else manufacturer and model. */
    private String description() {
        String friendly = null;
        if (Build.VERSION.SDK_INT >= 25) {
            try {
                friendly = android.provider.Settings.Global.getString(getContentResolver(),
                        android.provider.Settings.Global.DEVICE_NAME);
            } catch (RuntimeException ignored) {}
        }
        String make = Build.MANUFACTURER == null ? "" : Build.MANUFACTURER.trim();
        if (!make.isEmpty()) make = Character.toUpperCase(make.charAt(0)) + make.substring(1);
        String model = Build.MODEL == null ? "" : Build.MODEL.trim();
        if (friendly == null || friendly.trim().isEmpty() || friendly.trim().equalsIgnoreCase(model)) {
            friendly = model.toLowerCase().startsWith(make.toLowerCase()) ? model : make + " " + model;
        }
        friendly = friendly.trim();
        String code = deviceName();
        if (!friendly.toLowerCase().contains(code.toLowerCase())) friendly += " (" + code + ")";
        return friendly;
    }

    private void stopSession(int bye) {
        ui.removeCallbacks(retry);
        if (session != null) {
            session.stop(bye);
            session = null;
        }
    }

    private void showStatus(String text) {
        status.setText(text);
        status.setVisibility(View.VISIBLE);
    }

    // Session.Listener (called from worker threads)

    @Override
    public void onFirstFrame(final Session s) {
        ui.post(new Runnable() {
            @Override
            public void run() {
                if (s == session) status.setVisibility(View.GONE);
            }
        });
    }

    /** Letterbox modes whose aspect ratio differs from the panel instead of stretching them. */
    @Override
    public void onStreamSize(final Session s, final int w, final int h) {
        ui.post(new Runnable() {
            @Override
            public void run() {
                if (s != session || w <= 0 || h <= 0) return;
                View root = (View) view.getParent();
                int pw = root.getWidth(), ph = root.getHeight();
                if (pw <= 0 || ph <= 0) return;
                int vw = pw, vh = (int) ((long) pw * h / w);
                if (vh > ph) {
                    vh = ph;
                    vw = (int) ((long) ph * w / h);
                }
                view.setLayoutParams(new FrameLayout.LayoutParams(vw, vh, Gravity.CENTER));
            }
        });
    }

    @Override
    public void onEnded(final Session s, final boolean hostGoodbye) {
        ui.post(new Runnable() {
            @Override
            public void run() {
                if (s != session) return;
                session = null;
                if (hostGoodbye) {
                    finishAndRemoveTask();
                } else {
                    showStatus("USB Display\nWaiting for the computer…");
                    ui.postDelayed(retry, 500);
                }
            }
        });
    }
}
