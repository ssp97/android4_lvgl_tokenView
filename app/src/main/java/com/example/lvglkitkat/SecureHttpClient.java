package com.example.lvglkitkat;

import android.content.Context;

import org.conscrypt.Conscrypt;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.Socket;
import java.net.URL;
import java.security.KeyStore;
import java.security.SecureRandom;
import java.security.cert.Certificate;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.util.Collection;

import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.SSLSocketFactory;
import javax.net.ssl.TrustManager;
import javax.net.ssl.TrustManagerFactory;
import javax.net.ssl.X509TrustManager;

/** Strict TLS 1.2 HTTPS using both the system roots and the bundled Mozilla CA set. */
final class SecureHttpClient {
    static final class Response {
        final int status;
        final String body;

        Response(int status, String body) {
            this.status = status;
            this.body = body;
        }
    }

    private static final int CONNECT_TIMEOUT_MS = 10 * 1000;
    private static final int READ_TIMEOUT_MS = 15 * 1000;
    private static final int MAX_RESPONSE_BYTES = 256 * 1024;
    private final SSLSocketFactory socketFactory;

    SecureHttpClient(Context context) {
        try {
            X509TrustManager system = trustManager(null);
            KeyStore bundledStore = KeyStore.getInstance(KeyStore.getDefaultType());
            bundledStore.load(null);
            CertificateFactory factory = CertificateFactory.getInstance("X.509");
            InputStream input = context.getResources().openRawResource(R.raw.cacert);
            try {
                Collection<? extends Certificate> certificates = factory.generateCertificates(input);
                int index = 0;
                for(Certificate certificate : certificates) {
                    bundledStore.setCertificateEntry("mozilla-" + index++, certificate);
                }
            }
            finally {
                input.close();
            }
            X509TrustManager bundled = trustManager(bundledStore);
            SSLContext sslContext = SSLContext.getInstance("TLS", Conscrypt.newProvider());
            sslContext.init(null, new TrustManager[] { new CompositeTrustManager(system, bundled) },
                new SecureRandom());
            SSLSocketFactory conscryptFactory = sslContext.getSocketFactory();
            socketFactory = new Tls12SocketFactory(conscryptFactory);
        }
        catch(Exception error) {
            throw new IllegalStateException("Unable to initialize strict TLS", error);
        }
    }

    Response get(String url, String bearer, String accountId, String userAgent) throws IOException {
        HttpsURLConnection connection = open(url);
        connection.setRequestMethod("GET");
        connection.setRequestProperty("Accept", "application/json");
        connection.setRequestProperty("Authorization", "Bearer " + bearer);
        if(accountId != null && accountId.length() > 0) {
            connection.setRequestProperty("ChatGPT-Account-Id", accountId);
        }
        if(userAgent != null) connection.setRequestProperty("User-Agent", userAgent);
        return execute(connection, null);
    }

    Response postJson(String url, String body, String userAgent) throws IOException {
        HttpsURLConnection connection = open(url);
        connection.setRequestMethod("POST");
        connection.setRequestProperty("Accept", "application/json");
        connection.setRequestProperty("Content-Type", "application/json; charset=utf-8");
        if(userAgent != null) connection.setRequestProperty("User-Agent", userAgent);
        return execute(connection, body.getBytes("UTF-8"));
    }

    private HttpsURLConnection open(String url) throws IOException {
        HttpsURLConnection connection = (HttpsURLConnection)new URL(url).openConnection();
        connection.setConnectTimeout(CONNECT_TIMEOUT_MS);
        connection.setReadTimeout(READ_TIMEOUT_MS);
        connection.setUseCaches(false);
        connection.setInstanceFollowRedirects(false);
        connection.setSSLSocketFactory(socketFactory);
        connection.setHostnameVerifier(HttpsURLConnection.getDefaultHostnameVerifier());
        return connection;
    }

    private static Response execute(HttpsURLConnection connection, byte[] requestBody)
        throws IOException {
        try {
            if(requestBody != null) {
                connection.setDoOutput(true);
                connection.setFixedLengthStreamingMode(requestBody.length);
                OutputStream output = connection.getOutputStream();
                try {
                    output.write(requestBody);
                }
                finally {
                    output.close();
                }
            }
            int status = connection.getResponseCode();
            InputStream input = status >= 400 ? connection.getErrorStream() : connection.getInputStream();
            String body = input == null ? "" : readBounded(input);
            return new Response(status, body);
        }
        finally {
            connection.disconnect();
        }
    }

    private static String readBounded(InputStream input) throws IOException {
        try {
            ByteArrayOutputStream output = new ByteArrayOutputStream();
            byte[] buffer = new byte[4096];
            int total = 0;
            int count;
            while((count = input.read(buffer)) >= 0) {
                total += count;
                if(total > MAX_RESPONSE_BYTES) throw new IOException("Response too large");
                output.write(buffer, 0, count);
            }
            return output.toString("UTF-8");
        }
        finally {
            input.close();
        }
    }

    private static X509TrustManager trustManager(KeyStore keyStore) throws Exception {
        TrustManagerFactory factory = TrustManagerFactory.getInstance(
            TrustManagerFactory.getDefaultAlgorithm());
        factory.init(keyStore);
        TrustManager[] managers = factory.getTrustManagers();
        for(TrustManager manager : managers) {
            if(manager instanceof X509TrustManager) return (X509TrustManager)manager;
        }
        throw new IllegalStateException("No X509 trust manager");
    }

    private static final class CompositeTrustManager implements X509TrustManager {
        private final X509TrustManager first;
        private final X509TrustManager second;

        CompositeTrustManager(X509TrustManager first, X509TrustManager second) {
            this.first = first;
            this.second = second;
        }

        @Override
        public void checkClientTrusted(X509Certificate[] chain, String authType)
            throws java.security.cert.CertificateException {
            try {
                first.checkClientTrusted(chain, authType);
            }
            catch(java.security.cert.CertificateException ignored) {
                second.checkClientTrusted(chain, authType);
            }
        }

        @Override
        public void checkServerTrusted(X509Certificate[] chain, String authType)
            throws java.security.cert.CertificateException {
            try {
                first.checkServerTrusted(chain, authType);
            }
            catch(java.security.cert.CertificateException ignored) {
                second.checkServerTrusted(chain, authType);
            }
        }

        @Override
        public X509Certificate[] getAcceptedIssuers() {
            X509Certificate[] a = first.getAcceptedIssuers();
            X509Certificate[] b = second.getAcceptedIssuers();
            X509Certificate[] both = new X509Certificate[a.length + b.length];
            System.arraycopy(a, 0, both, 0, a.length);
            System.arraycopy(b, 0, both, a.length, b.length);
            return both;
        }
    }

    private static final class Tls12SocketFactory extends SSLSocketFactory {
        private final SSLSocketFactory delegate;

        Tls12SocketFactory(SSLSocketFactory delegate) {
            this.delegate = delegate;
        }

        private Socket enable(Socket socket, String host) {
            if(socket instanceof SSLSocket) {
                SSLSocket sslSocket = (SSLSocket)socket;
                // TLS 1.2 is the minimum; the bundled provider may negotiate TLS 1.3.
                sslSocket.setEnabledProtocols(new String[] { "TLSv1.3", "TLSv1.2" });
                if(host != null) {
                    // Conscrypt's API-19 adapter is intentionally platform-shaped, so use its
                    // public compatibility methods to enable SNI without unsafe casts.
                    try {
                        sslSocket.getClass().getMethod("setHostname", String.class)
                            .invoke(sslSocket, host);
                        sslSocket.getClass().getMethod("setUseSessionTickets", Boolean.TYPE)
                            .invoke(sslSocket, Boolean.TRUE);
                        byte[] http11 = new byte[] {
                            8, 'h', 't', 't', 'p', '/', '1', '.', '1'
                        };
                        sslSocket.getClass().getMethod("setAlpnProtocols", byte[].class)
                            .invoke(sslSocket, new Object[] { http11 });
                    }
                    catch(Exception error) {
                        throw new IllegalStateException("Unable to configure TLS SNI", error);
                    }
                }
            }
            return socket;
        }

        @Override public String[] getDefaultCipherSuites() { return delegate.getDefaultCipherSuites(); }
        @Override public String[] getSupportedCipherSuites() { return delegate.getSupportedCipherSuites(); }
        @Override public Socket createSocket(Socket socket, String host, int port, boolean autoClose)
            throws IOException { return enable(delegate.createSocket(socket, host, port, autoClose), host); }
        @Override public Socket createSocket(String host, int port) throws IOException {
            return enable(delegate.createSocket(host, port), host);
        }
        @Override public Socket createSocket(String host, int port, InetAddress local, int localPort)
            throws IOException { return enable(delegate.createSocket(host, port, local, localPort), host); }
        @Override public Socket createSocket(InetAddress host, int port) throws IOException {
            return enable(delegate.createSocket(host, port), host.getHostName());
        }
        @Override public Socket createSocket(InetAddress address, int port, InetAddress local,
                                             int localPort) throws IOException {
            return enable(delegate.createSocket(address, port, local, localPort), address.getHostName());
        }
    }
}
