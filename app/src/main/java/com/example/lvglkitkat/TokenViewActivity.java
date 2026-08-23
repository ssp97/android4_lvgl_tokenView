package com.example.lvglkitkat;

import android.app.NativeActivity;
import android.os.Bundle;
import android.view.View;
import android.view.Window;
import android.view.WindowManager;

/** Android lifecycle and secure-network host for the native LVGL dashboard. */
public final class TokenViewActivity extends NativeActivity {
    private final Object nativeLock = new Object();
    private long nativeHandle;
    private QuotaRepository repository;

    static {
        System.loadLibrary("lvgl_demo");
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        Window window = getWindow();
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        applyImmersiveMode();
        repository = new QuotaRepository(getApplicationContext(), new QuotaRepository.Listener() {
            @Override
            public void onQuotaSnapshot(QuotaRepository.Snapshot snapshot) {
                synchronized(nativeLock) {
                    if(nativeHandle == 0L) return;
                    nativeOnQuotaSnapshot(
                        nativeHandle,
                        snapshot.provider,
                        snapshot.state,
                        snapshot.fetchedAt,
                        snapshot.presentMask,
                        snapshot.sessionUsed,
                        snapshot.sessionResetsAt,
                        snapshot.weeklyUsed,
                        snapshot.weeklyResetsAt,
                        snapshot.monthlyUsed,
                        snapshot.monthlyResetsAt,
                        snapshot.errorCode);
                }
            }
        });
    }

    @Override
    protected void onResume() {
        super.onResume();
        applyImmersiveMode();
        if(repository != null) repository.start();
    }

    @Override
    protected void onPause() {
        if(repository != null) repository.stop();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        synchronized(nativeLock) {
            nativeHandle = 0L;
        }
        if(repository != null) repository.close();
        super.onDestroy();
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        if(hasFocus) applyImmersiveMode();
    }

    /** Called from android_main once its stack-owned state is ready, and with zero on exit. */
    public void setNativeHandle(long handle) {
        synchronized(nativeLock) {
            nativeHandle = handle;
        }
        if(handle != 0L && repository != null) repository.replayLatest();
    }

    /** Called by the LVGL refresh affordance. */
    public void requestQuotaRefresh() {
        if(repository != null) repository.refreshNow();
    }

    private void applyImmersiveMode() {
        getWindow().getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_LOW_PROFILE |
            View.SYSTEM_UI_FLAG_FULLSCREEN |
            View.SYSTEM_UI_FLAG_HIDE_NAVIGATION |
            View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY |
            View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN |
            View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION |
            View.SYSTEM_UI_FLAG_LAYOUT_STABLE);
    }

    private static native void nativeOnQuotaSnapshot(
        long nativeHandle,
        int provider,
        int state,
        long fetchedAt,
        int presentMask,
        int sessionUsed,
        long sessionResetsAt,
        int weeklyUsed,
        long weeklyResetsAt,
        int monthlyUsed,
        long monthlyResetsAt,
        String errorCode);
}
