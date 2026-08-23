package com.example.lvglkitkat;

import android.util.Base64;

import org.json.JSONObject;

import java.io.IOException;

/** Compatibility adapter for the usage endpoint used by the official Codex client. */
final class CodexQuotaProvider implements QuotaRepository.Provider {
    private static final String USAGE_URL = "https://chatgpt.com/backend-api/wham/usage";
    private static final String TOKEN_URL = "https://auth.openai.com/oauth/token";
    private static final String CLIENT_ID = "app_EMoamEEZ73f0CkXaXp7hrann";
    private static final String USER_AGENT = "codex-cli/TokenView-android";

    private final CredentialVault vault;
    private final SecureHttpClient http;

    CodexQuotaProvider(CredentialVault vault, SecureHttpClient http) {
        this.vault = vault;
        this.http = http;
    }

    @Override
    public QuotaRepository.FetchResult fetch() {
        CredentialVault.Credentials credentials = vault.load();
        if(isEmpty(credentials.codexAccessToken) || isEmpty(credentials.codexAccountId)) {
            return failure(QuotaRepository.STATE_AUTH_REQUIRED, "REPROVISION_CODEX", false);
        }

        try {
            SecureHttpClient.Response response = http.get(
                USAGE_URL, credentials.codexAccessToken, credentials.codexAccountId, USER_AGENT);
            if(response.status == 401) {
                credentials = refresh(credentials);
                if(credentials == null) {
                    return failure(QuotaRepository.STATE_AUTH_REQUIRED, "REPROVISION_CODEX", false);
                }
                response = http.get(
                    USAGE_URL, credentials.codexAccessToken, credentials.codexAccountId, USER_AGENT);
            }
            if(response.status == 401 || response.status == 403) {
                return failure(QuotaRepository.STATE_AUTH_REQUIRED, "REPROVISION_CODEX", false);
            }
            if(response.status >= 500) {
                return failure(QuotaRepository.STATE_ERROR, "CODEX_SERVER", true);
            }
            if(response.status < 200 || response.status >= 300) {
                return failure(QuotaRepository.STATE_ERROR, "CODEX_HTTP", false);
            }
            try {
                return new QuotaRepository.FetchResult(parseUsage(response.body), false);
            }
            catch(Exception invalidResponse) {
                return failure(QuotaRepository.STATE_ERROR, "CODEX_RESPONSE", false);
            }
        }
        catch(IOException networkError) {
            return failure(QuotaRepository.STATE_OFFLINE, "OFFLINE", true);
        }
    }

    private CredentialVault.Credentials refresh(CredentialVault.Credentials current) {
        if(isEmpty(current.codexRefreshToken)) return null;
        try {
            JSONObject body = new JSONObject();
            body.put("client_id", CLIENT_ID);
            body.put("grant_type", "refresh_token");
            body.put("refresh_token", current.codexRefreshToken);
            SecureHttpClient.Response response = http.postJson(TOKEN_URL, body.toString(), USER_AGENT);
            if(response.status < 200 || response.status >= 300) return null;

            JSONObject json = new JSONObject(response.body);
            String accessToken = emptyToNull(json.optString("access_token", null));
            if(accessToken == null) return null;
            String refreshToken = emptyToNull(json.optString("refresh_token", null));
            String accountId = findAccountId(json, accessToken);
            if(accountId == null) accountId = current.codexAccountId;
            long expiresAt = System.currentTimeMillis() + json.optLong("expires_in", 3600L) * 1000L;
            if(!vault.updateCodex(accessToken, refreshToken, accountId, expiresAt)) return null;
            return vault.load();
        }
        catch(Exception ignored) {
            return null;
        }
    }

    static QuotaRepository.Snapshot parseUsage(String body) throws Exception {
        JSONObject root = new JSONObject(body);
        JSONObject rateLimit = root.optJSONObject("rate_limit");
        if(rateLimit == null) throw new IllegalArgumentException("Missing rate limit");

        QuotaRepository.Snapshot snapshot = new QuotaRepository.Snapshot(
            QuotaRepository.PROVIDER_CODEX);
        snapshot.state = QuotaRepository.STATE_FRESH;
        snapshot.fetchedAt = System.currentTimeMillis();
        addWindow(snapshot, rateLimit.optJSONObject("primary_window"));
        addWindow(snapshot, rateLimit.optJSONObject("secondary_window"));
        if(snapshot.presentMask == 0) throw new IllegalArgumentException("Missing windows");

        if(rateLimit.optBoolean("limit_reached", false) || !rateLimit.optBoolean("allowed", true)) {
            if((snapshot.presentMask & QuotaRepository.MASK_SESSION) != 0) snapshot.sessionUsed = 100;
            if((snapshot.presentMask & QuotaRepository.MASK_WEEKLY) != 0) snapshot.weeklyUsed = 100;
        }
        return snapshot;
    }

    private static void addWindow(QuotaRepository.Snapshot snapshot, JSONObject window) {
        if(window == null) return;
        long durationSeconds = window.optLong("limit_window_seconds", 0L);
        if(durationSeconds <= 0L) return;
        int used = QuotaRepository.clampPercent(window.optDouble("used_percent", 0.0));
        long resetsAt = window.optLong("reset_at", 0L);
        if(resetsAt > 0L && resetsAt < 100000000000L) resetsAt *= 1000L;
        if(resetsAt <= 0L) {
            resetsAt = System.currentTimeMillis() +
                Math.max(0L, window.optLong("reset_after_seconds", 0L)) * 1000L;
        }

        // Classification follows duration, never the primary/secondary field position.
        if(durationSeconds <= 24L * 60L * 60L) {
            snapshot.presentMask |= QuotaRepository.MASK_SESSION;
            snapshot.sessionUsed = used;
            snapshot.sessionResetsAt = resetsAt;
        }
        else {
            snapshot.presentMask |= QuotaRepository.MASK_WEEKLY;
            snapshot.weeklyUsed = used;
            snapshot.weeklyResetsAt = resetsAt;
        }
    }

    private static String findAccountId(JSONObject tokenResponse, String accessToken) {
        String direct = emptyToNull(tokenResponse.optString("account_id", null));
        if(direct != null) return direct;
        try {
            String[] parts = accessToken.split("\\.");
            if(parts.length < 2) return null;
            JSONObject claims = new JSONObject(new String(
                Base64.decode(parts[1], Base64.URL_SAFE | Base64.NO_WRAP | Base64.NO_PADDING), "UTF-8"));
            direct = emptyToNull(claims.optString("chatgpt_account_id", null));
            if(direct != null) return direct;
            JSONObject auth = claims.optJSONObject("https://api.openai.com/auth");
            if(auth != null) return emptyToNull(auth.optString("chatgpt_account_id", null));
        }
        catch(Exception ignored) {
        }
        return null;
    }

    private static QuotaRepository.FetchResult failure(int state, String code, boolean retry) {
        QuotaRepository.Snapshot snapshot = new QuotaRepository.Snapshot(
            QuotaRepository.PROVIDER_CODEX);
        snapshot.state = state;
        snapshot.errorCode = code;
        return new QuotaRepository.FetchResult(snapshot, retry);
    }

    private static boolean isEmpty(String value) {
        return value == null || value.length() == 0;
    }

    private static String emptyToNull(String value) {
        return isEmpty(value) ? null : value;
    }
}
