package com.example.lvglkitkat;

import org.json.JSONObject;

import java.io.IOException;
import java.text.ParseException;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;
import java.util.TimeZone;

/** Adapter for OpenCode Go's public usage route. */
final class OpenCodeQuotaProvider implements QuotaRepository.Provider {
    private static final String USAGE_URL = "https://opencode.ai/zen/go/v1/usage";
    private static final String USER_AGENT = "TokenView/1.0 Android/4.4";

    private final CredentialVault vault;
    private final SecureHttpClient http;

    OpenCodeQuotaProvider(CredentialVault vault, SecureHttpClient http) {
        this.vault = vault;
        this.http = http;
    }

    @Override
    public QuotaRepository.FetchResult fetch() {
        CredentialVault.Credentials credentials = vault.load();
        if(credentials.openCodeApiKey == null || credentials.openCodeApiKey.length() == 0) {
            return failure(QuotaRepository.STATE_AUTH_REQUIRED, "REPROVISION_OPENCODE", false);
        }
        try {
            SecureHttpClient.Response response = http.get(
                USAGE_URL, credentials.openCodeApiKey, null, USER_AGENT);
            if(response.status == 401 || response.status == 403) {
                return failure(QuotaRepository.STATE_AUTH_REQUIRED, "REPROVISION_OPENCODE", false);
            }
            if(response.status >= 500) {
                return failure(QuotaRepository.STATE_ERROR, "OPENCODE_SERVER", true);
            }
            if(response.status < 200 || response.status >= 300) {
                return failure(QuotaRepository.STATE_ERROR, "OPENCODE_HTTP", false);
            }
            try {
                return new QuotaRepository.FetchResult(parseUsage(response.body), false);
            }
            catch(Exception invalidResponse) {
                return failure(QuotaRepository.STATE_ERROR, "OPENCODE_RESPONSE", false);
            }
        }
        catch(IOException networkError) {
            return failure(QuotaRepository.STATE_OFFLINE, "OFFLINE", true);
        }
    }

    static QuotaRepository.Snapshot parseUsage(String body) throws Exception {
        JSONObject root = new JSONObject(body);
        JSONObject usage = root.optJSONObject("usage");
        if(usage == null) throw new IllegalArgumentException("Missing usage");
        QuotaRepository.Snapshot snapshot = new QuotaRepository.Snapshot(
            QuotaRepository.PROVIDER_OPENCODE);
        snapshot.state = QuotaRepository.STATE_FRESH;
        snapshot.fetchedAt = System.currentTimeMillis();
        addWindow(snapshot, usage.optJSONObject("rolling"), QuotaRepository.MASK_SESSION);
        addWindow(snapshot, usage.optJSONObject("weekly"), QuotaRepository.MASK_WEEKLY);
        addWindow(snapshot, usage.optJSONObject("monthly"), QuotaRepository.MASK_MONTHLY);
        return snapshot;
    }

    private static void addWindow(QuotaRepository.Snapshot snapshot, JSONObject window, int mask) {
        if(window == null) return;
        int used = QuotaRepository.clampPercent(window.optDouble("percent", 0.0));
        if("rate-limited".equalsIgnoreCase(window.optString("status", ""))) used = 100;
        long reset = parseReset(window.opt("resetsAt"));
        snapshot.presentMask |= mask;
        if(mask == QuotaRepository.MASK_SESSION) {
            snapshot.sessionUsed = used;
            snapshot.sessionResetsAt = reset;
        }
        else if(mask == QuotaRepository.MASK_WEEKLY) {
            snapshot.weeklyUsed = used;
            snapshot.weeklyResetsAt = reset;
        }
        else {
            snapshot.monthlyUsed = used;
            snapshot.monthlyResetsAt = reset;
        }
    }

    private static long parseReset(Object value) {
        if(value instanceof Number) {
            long timestamp = ((Number)value).longValue();
            return timestamp < 100000000000L ? timestamp * 1000L : timestamp;
        }
        if(!(value instanceof String)) return 0L;
        String text = (String)value;
        String[] patterns = new String[] {
            "yyyy-MM-dd'T'HH:mm:ss.SSS'Z'",
            "yyyy-MM-dd'T'HH:mm:ss'Z'"
        };
        for(int index = 0; index < patterns.length; ++index) {
            SimpleDateFormat format = new SimpleDateFormat(patterns[index], Locale.US);
            format.setLenient(false);
            format.setTimeZone(TimeZone.getTimeZone("UTC"));
            try {
                Date date = format.parse(text);
                if(date != null) return date.getTime();
            }
            catch(ParseException ignored) {
            }
        }
        return 0L;
    }

    private static QuotaRepository.FetchResult failure(int state, String code, boolean retry) {
        QuotaRepository.Snapshot snapshot = new QuotaRepository.Snapshot(
            QuotaRepository.PROVIDER_OPENCODE);
        snapshot.state = state;
        snapshot.errorCode = code;
        return new QuotaRepository.FetchResult(snapshot, retry);
    }
}
