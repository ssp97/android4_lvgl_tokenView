package com.example.lvglkitkat;

import android.content.Context;
import android.content.SharedPreferences;
import android.security.KeyPairGeneratorSpec;
import android.util.Base64;

import org.json.JSONException;
import org.json.JSONObject;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.math.BigInteger;
import java.nio.charset.Charset;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.MessageDigest;
import java.security.PrivateKey;
import java.security.SecureRandom;
import java.security.cert.X509Certificate;
import java.util.Arrays;
import java.util.Calendar;
import java.util.GregorianCalendar;

import javax.crypto.Cipher;
import javax.crypto.Mac;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;
import javax.security.auth.x500.X500Principal;

/** API 19 credential storage: AndroidKeyStore RSA wraps an AES/HMAC master secret. */
final class CredentialVault {
    static final class Credentials {
        String codexAccessToken;
        String codexRefreshToken;
        String codexAccountId;
        long codexExpiresAt;
        String openCodeApiKey;

        Credentials copy() {
            Credentials copy = new Credentials();
            copy.codexAccessToken = codexAccessToken;
            copy.codexRefreshToken = codexRefreshToken;
            copy.codexAccountId = codexAccountId;
            copy.codexExpiresAt = codexExpiresAt;
            copy.openCodeApiKey = openCodeApiKey;
            return copy;
        }
    }

    private static final String PREFS = "credential_vault_v1";
    private static final String KEY_ALIAS = "token_view_rsa_v1";
    private static final String WRAPPED_MASTER = "wrapped_master";
    private static final String ENCRYPTED_CREDENTIALS = "encrypted_credentials";
    private static final String IMPORT_FILE = "quota-provision.json";
    private static final Charset UTF8 = Charset.forName("UTF-8");
    private static final SecureRandom RANDOM = new SecureRandom();

    private final Context context;
    private final SharedPreferences preferences;

    CredentialVault(Context context) {
        this.context = context;
        this.preferences = context.getSharedPreferences(PREFS, Context.MODE_PRIVATE);
        importProvisioningFile();
    }

    synchronized Credentials load() {
        String blob = preferences.getString(ENCRYPTED_CREDENTIALS, null);
        if(blob == null) return new Credentials();
        try {
            return fromJson(new JSONObject(new String(decrypt(blob), UTF8)));
        }
        catch(Exception ignored) {
            return new Credentials();
        }
    }

    synchronized boolean updateCodex(String accessToken, String refreshToken,
                                     String accountId, long expiresAt) {
        Credentials credentials = load();
        credentials.codexAccessToken = accessToken;
        if(refreshToken != null && refreshToken.length() > 0) {
            credentials.codexRefreshToken = refreshToken;
        }
        if(accountId != null && accountId.length() > 0) credentials.codexAccountId = accountId;
        credentials.codexExpiresAt = expiresAt;
        return store(credentials);
    }

    private synchronized boolean store(Credentials credentials) {
        try {
            String blob = encrypt(toJson(credentials).toString().getBytes(UTF8));
            return preferences.edit().putString(ENCRYPTED_CREDENTIALS, blob).commit();
        }
        catch(Exception ignored) {
            return false;
        }
    }

    private void importProvisioningFile() {
        File source = new File(context.getFilesDir(), IMPORT_FILE);
        if(!source.isFile()) return;
        byte[] plaintext = null;
        try {
            plaintext = readBounded(source, 64 * 1024);
            JSONObject root = new JSONObject(new String(plaintext, UTF8));
            if(root.optInt("schemaVersion", 0) != 1) return;

            Credentials imported = new Credentials();
            JSONObject codex = root.optJSONObject("codex");
            if(codex != null) {
                imported.codexAccessToken = emptyToNull(codex.optString("accessToken", null));
                imported.codexRefreshToken = emptyToNull(codex.optString("refreshToken", null));
                imported.codexAccountId = emptyToNull(codex.optString("accountId", null));
                imported.codexExpiresAt = codex.optLong("expiresAt", 0L);
            }
            JSONObject openCode = root.optJSONObject("opencode");
            if(openCode != null) {
                imported.openCodeApiKey = emptyToNull(openCode.optString("apiKey", null));
            }
            store(imported);
        }
        catch(Exception ignored) {
            // Deliberately omit input and exception text: either may contain credential material.
        }
        finally {
            if(plaintext != null) Arrays.fill(plaintext, (byte)0);
            wipeAndDelete(source);
        }
    }

    private byte[] getOrCreateMasterSecret() throws Exception {
        KeyStore keyStore = KeyStore.getInstance("AndroidKeyStore");
        keyStore.load(null);
        if(!keyStore.containsAlias(KEY_ALIAS)) {
            Calendar start = new GregorianCalendar();
            Calendar end = new GregorianCalendar();
            end.add(Calendar.YEAR, 30);
            KeyPairGeneratorSpec spec = new KeyPairGeneratorSpec.Builder(context)
                .setAlias(KEY_ALIAS)
                .setSubject(new X500Principal("CN=Token View Credential Vault"))
                .setSerialNumber(BigInteger.ONE)
                .setStartDate(start.getTime())
                .setEndDate(end.getTime())
                .setKeySize(2048)
                .build();
            KeyPairGenerator generator = KeyPairGenerator.getInstance("RSA", "AndroidKeyStore");
            generator.initialize(spec);
            generator.generateKeyPair();
        }

        String wrapped = preferences.getString(WRAPPED_MASTER, null);
        if(wrapped == null) {
            byte[] master = new byte[32];
            RANDOM.nextBytes(master);
            X509Certificate certificate = (X509Certificate)keyStore.getCertificate(KEY_ALIAS);
            Cipher cipher = Cipher.getInstance("RSA/ECB/PKCS1Padding");
            cipher.init(Cipher.ENCRYPT_MODE, certificate.getPublicKey());
            String encoded = Base64.encodeToString(cipher.doFinal(master), Base64.NO_WRAP);
            if(!preferences.edit().putString(WRAPPED_MASTER, encoded).commit()) {
                Arrays.fill(master, (byte)0);
                throw new IOException("Unable to persist wrapped key");
            }
            return master;
        }

        PrivateKey privateKey = (PrivateKey)keyStore.getKey(KEY_ALIAS, null);
        Cipher cipher = Cipher.getInstance("RSA/ECB/PKCS1Padding");
        cipher.init(Cipher.DECRYPT_MODE, privateKey);
        return cipher.doFinal(Base64.decode(wrapped, Base64.NO_WRAP));
    }

    private String encrypt(byte[] plaintext) throws Exception {
        byte[] master = getOrCreateMasterSecret();
        try {
            byte[] iv = new byte[16];
            RANDOM.nextBytes(iv);
            Cipher cipher = Cipher.getInstance("AES/CBC/PKCS5Padding");
            cipher.init(Cipher.ENCRYPT_MODE,
                new SecretKeySpec(Arrays.copyOfRange(master, 0, 16), "AES"),
                new IvParameterSpec(iv));
            byte[] ciphertext = cipher.doFinal(plaintext);
            byte[] versioned = concat(new byte[] { 1 }, iv, ciphertext);

            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(Arrays.copyOfRange(master, 16, 32), "HmacSHA256"));
            byte[] tag = mac.doFinal(versioned);
            return Base64.encodeToString(concat(versioned, tag), Base64.NO_WRAP);
        }
        finally {
            Arrays.fill(master, (byte)0);
        }
    }

    private byte[] decrypt(String encoded) throws Exception {
        byte[] packed = Base64.decode(encoded, Base64.NO_WRAP);
        if(packed.length < 1 + 16 + 32 || packed[0] != 1) throw new IOException("Invalid vault");
        byte[] master = getOrCreateMasterSecret();
        try {
            int tagOffset = packed.length - 32;
            byte[] versioned = Arrays.copyOfRange(packed, 0, tagOffset);
            byte[] suppliedTag = Arrays.copyOfRange(packed, tagOffset, packed.length);
            Mac mac = Mac.getInstance("HmacSHA256");
            mac.init(new SecretKeySpec(Arrays.copyOfRange(master, 16, 32), "HmacSHA256"));
            if(!MessageDigest.isEqual(mac.doFinal(versioned), suppliedTag)) {
                throw new IOException("Vault authentication failed");
            }
            byte[] iv = Arrays.copyOfRange(packed, 1, 17);
            byte[] ciphertext = Arrays.copyOfRange(packed, 17, tagOffset);
            Cipher cipher = Cipher.getInstance("AES/CBC/PKCS5Padding");
            cipher.init(Cipher.DECRYPT_MODE,
                new SecretKeySpec(Arrays.copyOfRange(master, 0, 16), "AES"),
                new IvParameterSpec(iv));
            return cipher.doFinal(ciphertext);
        }
        finally {
            Arrays.fill(master, (byte)0);
            Arrays.fill(packed, (byte)0);
        }
    }

    private static JSONObject toJson(Credentials credentials) throws JSONException {
        JSONObject root = new JSONObject();
        root.put("schemaVersion", 1);
        JSONObject codex = new JSONObject();
        codex.put("accessToken", nullToEmpty(credentials.codexAccessToken));
        codex.put("refreshToken", nullToEmpty(credentials.codexRefreshToken));
        codex.put("accountId", nullToEmpty(credentials.codexAccountId));
        codex.put("expiresAt", credentials.codexExpiresAt);
        root.put("codex", codex);
        JSONObject openCode = new JSONObject();
        openCode.put("apiKey", nullToEmpty(credentials.openCodeApiKey));
        root.put("opencode", openCode);
        return root;
    }

    private static Credentials fromJson(JSONObject root) {
        Credentials credentials = new Credentials();
        JSONObject codex = root.optJSONObject("codex");
        if(codex != null) {
            credentials.codexAccessToken = emptyToNull(codex.optString("accessToken", null));
            credentials.codexRefreshToken = emptyToNull(codex.optString("refreshToken", null));
            credentials.codexAccountId = emptyToNull(codex.optString("accountId", null));
            credentials.codexExpiresAt = codex.optLong("expiresAt", 0L);
        }
        JSONObject openCode = root.optJSONObject("opencode");
        if(openCode != null) {
            credentials.openCodeApiKey = emptyToNull(openCode.optString("apiKey", null));
        }
        return credentials;
    }

    private static byte[] readBounded(File file, int maximum) throws IOException {
        FileInputStream input = new FileInputStream(file);
        try {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            int total = 0;
            int count;
            while((count = input.read(buffer)) >= 0) {
                total += count;
                if(total > maximum) throw new IOException("Provisioning input too large");
                output.write(buffer, 0, count);
            }
            return output.toByteArray();
        }
        finally {
            input.close();
        }
    }

    private static void wipeAndDelete(File file) {
        if(!file.exists()) return;
        FileOutputStream output = null;
        try {
            long remaining = file.length();
            output = new FileOutputStream(file, false);
            byte[] zeroes = new byte[4096];
            while(remaining > 0L) {
                int count = (int)Math.min((long)zeroes.length, remaining);
                output.write(zeroes, 0, count);
                remaining -= count;
            }
            output.getFD().sync();
        }
        catch(IOException ignored) {
        }
        finally {
            if(output != null) {
                try { output.close(); } catch(IOException ignored) { }
            }
            //noinspection ResultOfMethodCallIgnored
            file.delete();
        }
    }

    private static byte[] concat(byte[] first, byte[] second, byte[] third) {
        byte[] result = new byte[first.length + second.length + third.length];
        System.arraycopy(first, 0, result, 0, first.length);
        System.arraycopy(second, 0, result, first.length, second.length);
        System.arraycopy(third, 0, result, first.length + second.length, third.length);
        return result;
    }

    private static byte[] concat(byte[] first, byte[] second) {
        byte[] result = new byte[first.length + second.length];
        System.arraycopy(first, 0, result, 0, first.length);
        System.arraycopy(second, 0, result, first.length, second.length);
        return result;
    }

    private static String emptyToNull(String value) {
        return value == null || value.length() == 0 ? null : value;
    }

    private static String nullToEmpty(String value) {
        return value == null ? "" : value;
    }
}
