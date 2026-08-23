package com.example.lvglkitkat;

import android.content.Context;
import android.content.SharedPreferences;

import org.json.JSONObject;

import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** Refreshes both suppliers independently and exposes normalized, secret-free snapshots. */
final class QuotaRepository {
    interface Listener {
        void onQuotaSnapshot(Snapshot snapshot);
    }

    static final int PROVIDER_CODEX = 0;
    static final int PROVIDER_OPENCODE = 1;

    static final int STATE_LOADING = 0;
    static final int STATE_FRESH = 1;
    static final int STATE_STALE = 2;
    static final int STATE_OFFLINE = 3;
    static final int STATE_AUTH_REQUIRED = 4;
    static final int STATE_ERROR = 5;

    static final int MASK_SESSION = 1;
    static final int MASK_WEEKLY = 2;
    static final int MASK_MONTHLY = 4;

    private static final long REFRESH_INTERVAL_MS = 60L * 1000L;
    private static final long STALE_AFTER_MS = 5L * 60L * 1000L;
    private static final long RETRY_DELAY_MS = 5L * 1000L;
    private static final String CACHE_PREFS = "quota_cache_v1";

    static final class Snapshot {
        int provider;
        int state;
        long fetchedAt;
        int presentMask;
        int sessionUsed = -1;
        long sessionResetsAt;
        int weeklyUsed = -1;
        long weeklyResetsAt;
        int monthlyUsed = -1;
        long monthlyResetsAt;
        String errorCode = "";

        Snapshot(int provider) {
            this.provider = provider;
        }

        Snapshot copy() {
            Snapshot copy = new Snapshot(provider);
            copy.state = state;
            copy.fetchedAt = fetchedAt;
            copy.presentMask = presentMask;
            copy.sessionUsed = sessionUsed;
            copy.sessionResetsAt = sessionResetsAt;
            copy.weeklyUsed = weeklyUsed;
            copy.weeklyResetsAt = weeklyResetsAt;
            copy.monthlyUsed = monthlyUsed;
            copy.monthlyResetsAt = monthlyResetsAt;
            copy.errorCode = errorCode;
            return copy;
        }
    }

    static final class FetchResult {
        final Snapshot snapshot;
        final boolean transientFailure;

        FetchResult(Snapshot snapshot, boolean transientFailure) {
            this.snapshot = snapshot;
            this.transientFailure = transientFailure;
        }
    }

    interface Provider {
        FetchResult fetch();
    }

    private final Object lifecycleLock = new Object();
    private final ScheduledThreadPoolExecutor executor = new ScheduledThreadPoolExecutor(2);
    private final AtomicBoolean codexRunning = new AtomicBoolean();
    private final AtomicBoolean openCodeRunning = new AtomicBoolean();
    private final Listener listener;
    private final SharedPreferences cache;
    private final Provider codexProvider;
    private final Provider openCodeProvider;
    private volatile Snapshot latestCodex;
    private volatile Snapshot latestOpenCode;
    private ScheduledFuture<?> periodic;
    private boolean foreground;
    private int generation;

    QuotaRepository(Context context, Listener listener) {
        Context applicationContext = context.getApplicationContext();
        this.listener = listener;
        this.cache = applicationContext.getSharedPreferences(CACHE_PREFS, Context.MODE_PRIVATE);
        CredentialVault vault = new CredentialVault(applicationContext);
        SecureHttpClient http = new SecureHttpClient(applicationContext);
        this.codexProvider = new CodexQuotaProvider(vault, http);
        this.openCodeProvider = new OpenCodeQuotaProvider(vault, http);
        this.latestCodex = readCache(PROVIDER_CODEX);
        this.latestOpenCode = readCache(PROVIDER_OPENCODE);
    }

    void start() {
        final int activeGeneration;
        synchronized(lifecycleLock) {
            if(foreground) return;
            foreground = true;
            activeGeneration = ++generation;
        }
        replayLatest();
        synchronized(lifecycleLock) {
            if(!foreground || generation != activeGeneration) return;
            periodic = executor.scheduleAtFixedRate(new Runnable() {
                @Override
                public void run() {
                    refreshBoth(activeGeneration);
                }
            }, 0L, REFRESH_INTERVAL_MS, TimeUnit.MILLISECONDS);
        }
    }

    void stop() {
        synchronized(lifecycleLock) {
            foreground = false;
            generation++;
            if(periodic != null) periodic.cancel(false);
            periodic = null;
        }
    }

    void close() {
        stop();
        executor.shutdownNow();
    }

    void refreshNow() {
        final int activeGeneration;
        synchronized(lifecycleLock) {
            if(!foreground) return;
            activeGeneration = generation;
        }
        refreshBoth(activeGeneration);
    }

    void replayLatest() {
        Snapshot codex = latestCodex;
        Snapshot openCode = latestOpenCode;
        if(codex != null) dispatch(codex);
        else dispatch(emptyLoading(PROVIDER_CODEX));
        if(openCode != null) dispatch(openCode);
        else dispatch(emptyLoading(PROVIDER_OPENCODE));
    }

    private void refreshBoth(int activeGeneration) {
        submitProvider(codexProvider, PROVIDER_CODEX, codexRunning, activeGeneration);
        submitProvider(openCodeProvider, PROVIDER_OPENCODE, openCodeRunning, activeGeneration);
    }

    private void submitProvider(final Provider provider, final int providerId,
                                final AtomicBoolean running, final int activeGeneration) {
        if(!isActive(activeGeneration) || !running.compareAndSet(false, true)) return;
        Snapshot previous = providerId == PROVIDER_CODEX ? latestCodex : latestOpenCode;
        if(previous == null) dispatch(emptyLoading(providerId));

        executor.execute(new Runnable() {
            @Override
            public void run() {
                try {
                    FetchResult result = provider.fetch();
                    if(result.transientFailure && isActive(activeGeneration)) {
                        try {
                            Thread.sleep(RETRY_DELAY_MS);
                        }
                        catch(InterruptedException interrupted) {
                            Thread.currentThread().interrupt();
                            return;
                        }
                        if(isActive(activeGeneration)) result = provider.fetch();
                    }
                    if(!isActive(activeGeneration)) return;
                    applyResult(providerId, result.snapshot);
                }
                finally {
                    running.set(false);
                }
            }
        });
    }

    private void applyResult(int providerId, Snapshot result) {
        if(result.state == STATE_FRESH) {
            saveCache(result);
            if(providerId == PROVIDER_CODEX) latestCodex = result.copy();
            else latestOpenCode = result.copy();
            dispatch(result);
            return;
        }

        Snapshot cached = providerId == PROVIDER_CODEX ? latestCodex : latestOpenCode;
        if(cached != null) {
            Snapshot combined = cached.copy();
            if(result.state != STATE_AUTH_REQUIRED && combined.fetchedAt > 0L &&
               System.currentTimeMillis() - combined.fetchedAt > STALE_AFTER_MS) {
                combined.state = STATE_STALE;
            }
            else {
                combined.state = result.state;
            }
            combined.errorCode = result.errorCode;
            if(providerId == PROVIDER_CODEX) latestCodex = combined.copy();
            else latestOpenCode = combined.copy();
            dispatch(combined);
        }
        else {
            if(providerId == PROVIDER_CODEX) latestCodex = result.copy();
            else latestOpenCode = result.copy();
            dispatch(result);
        }
    }

    private boolean isActive(int activeGeneration) {
        synchronized(lifecycleLock) {
            return foreground && generation == activeGeneration;
        }
    }

    private void dispatch(Snapshot snapshot) {
        listener.onQuotaSnapshot(snapshot.copy());
    }

    private static Snapshot emptyLoading(int provider) {
        Snapshot loading = new Snapshot(provider);
        loading.state = STATE_LOADING;
        loading.errorCode = "LOADING";
        return loading;
    }

    private static Snapshot withCurrentFreshness(Snapshot source) {
        Snapshot snapshot = source.copy();
        if(snapshot.fetchedAt <= 0L || System.currentTimeMillis() - snapshot.fetchedAt > STALE_AFTER_MS) {
            snapshot.state = STATE_STALE;
            snapshot.errorCode = "STALE";
        }
        else {
            snapshot.state = STATE_FRESH;
            snapshot.errorCode = "";
        }
        return snapshot;
    }

    private void saveCache(Snapshot snapshot) {
        try {
            JSONObject json = new JSONObject();
            json.put("provider", snapshot.provider);
            json.put("fetchedAt", snapshot.fetchedAt);
            json.put("presentMask", snapshot.presentMask);
            json.put("sessionUsed", snapshot.sessionUsed);
            json.put("sessionResetsAt", snapshot.sessionResetsAt);
            json.put("weeklyUsed", snapshot.weeklyUsed);
            json.put("weeklyResetsAt", snapshot.weeklyResetsAt);
            json.put("monthlyUsed", snapshot.monthlyUsed);
            json.put("monthlyResetsAt", snapshot.monthlyResetsAt);
            cache.edit().putString(cacheKey(snapshot.provider), json.toString()).commit();
        }
        catch(Exception ignored) {
        }
    }

    private Snapshot readCache(int provider) {
        String value = cache.getString(cacheKey(provider), null);
        if(value == null) return null;
        try {
            JSONObject json = new JSONObject(value);
            Snapshot snapshot = new Snapshot(provider);
            snapshot.fetchedAt = json.optLong("fetchedAt", 0L);
            snapshot.presentMask = json.optInt("presentMask", 0);
            snapshot.sessionUsed = json.optInt("sessionUsed", -1);
            snapshot.sessionResetsAt = json.optLong("sessionResetsAt", 0L);
            snapshot.weeklyUsed = json.optInt("weeklyUsed", -1);
            snapshot.weeklyResetsAt = json.optLong("weeklyResetsAt", 0L);
            snapshot.monthlyUsed = json.optInt("monthlyUsed", -1);
            snapshot.monthlyResetsAt = json.optLong("monthlyResetsAt", 0L);
            return withCurrentFreshness(snapshot);
        }
        catch(Exception ignored) {
            return null;
        }
    }

    private static String cacheKey(int provider) {
        return provider == PROVIDER_CODEX ? "codex" : "opencode";
    }

    static int clampPercent(double percent) {
        return Math.max(0, Math.min(100, (int)Math.round(percent)));
    }
}
