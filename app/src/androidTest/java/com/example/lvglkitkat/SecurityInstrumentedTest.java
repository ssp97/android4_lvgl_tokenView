package com.example.lvglkitkat;

import android.content.Context;
import android.content.SharedPreferences;

import androidx.test.ext.junit.runners.AndroidJUnit4;
import androidx.test.platform.app.InstrumentationRegistry;

import org.junit.After;
import org.junit.Assume;
import org.junit.Before;
import org.junit.Test;
import org.junit.runner.RunWith;

import java.io.File;
import java.io.FileOutputStream;
import java.security.KeyStore;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertTrue;

@RunWith(AndroidJUnit4.class)
public final class SecurityInstrumentedTest {
    private static final String VAULT_PREFS = "credential_vault_v1";
    private static final String KEY_ALIAS = "token_view_rsa_v1";
    private Context context;

    @Before
    public void setUp() throws Exception {
        context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        cleanVault();
    }

    @After
    public void tearDown() throws Exception {
        cleanVault();
    }

    @Test
    public void provisioningIsEncryptedAndTamperingIsRejected() throws Exception {
        String provisioning = "{\"schemaVersion\":1,\"codex\":{" +
            "\"accessToken\":\"fake-access\",\"refreshToken\":\"fake-refresh\"," +
            "\"accountId\":\"fake-account\",\"expiresAt\":123}," +
            "\"opencode\":{\"apiKey\":\"fake-key\"}}";
        File source = new File(context.getFilesDir(), "quota-provision.json");
        FileOutputStream output = new FileOutputStream(source);
        output.write(provisioning.getBytes("UTF-8"));
        output.close();

        CredentialVault vault = new CredentialVault(context);
        CredentialVault.Credentials credentials = vault.load();
        assertEquals("fake-access", credentials.codexAccessToken);
        assertEquals("fake-refresh", credentials.codexRefreshToken);
        assertEquals("fake-account", credentials.codexAccountId);
        assertEquals("fake-key", credentials.openCodeApiKey);
        assertFalse(source.exists());

        SharedPreferences preferences = context.getSharedPreferences(VAULT_PREFS, Context.MODE_PRIVATE);
        String encrypted = preferences.getString("encrypted_credentials", null);
        assertNotNull(encrypted);
        assertFalse(encrypted.contains("fake-access"));
        char replacement = encrypted.charAt(encrypted.length() - 1) == 'A' ? 'B' : 'A';
        String tampered = encrypted.substring(0, encrypted.length() - 1) + replacement;
        assertTrue(preferences.edit().putString("encrypted_credentials", tampered).commit());
        credentials = vault.load();
        assertTrue(credentials.codexAccessToken == null);
        assertTrue(credentials.openCodeApiKey == null);
    }

    @Test
    public void tls12ConnectsToAuthAndOpenCode() throws Exception {
        SecureHttpClient http = new SecureHttpClient(context);
        assertTrue(http.get("https://auth.openai.com/", "invalid", null,
            "TokenView-Test").status > 0);
        assertTrue(http.get("https://opencode.ai/zen/go/v1/usage",
            "invalid", null, "TokenView-Test").status > 0);
    }

    @Test
    public void chatGptEdgeAcceptsStrictTlsWhenNetworkAllowsIt() throws Exception {
        SecureHttpClient http = new SecureHttpClient(context);
        try {
            assertTrue(http.get("https://chatgpt.com/backend-api/wham/usage",
                "invalid", "invalid", "TokenView-Test").status > 0);
        }
        catch(java.io.IOException edgeReset) {
            Assume.assumeNoException("Current ChatGPT edge reset the KitKat TLS client", edgeReset);
        }
    }

    private void cleanVault() throws Exception {
        context.getSharedPreferences(VAULT_PREFS, Context.MODE_PRIVATE).edit().clear().commit();
        File source = new File(context.getFilesDir(), "quota-provision.json");
        if(source.exists()) assertTrue(source.delete());
        KeyStore keyStore = KeyStore.getInstance("AndroidKeyStore");
        keyStore.load(null);
        if(keyStore.containsAlias(KEY_ALIAS)) keyStore.deleteEntry(KEY_ALIAS);
    }
}
