/* SPDX-License-Identifier: GPL-2.0-only */
package org.subahibi.mobile;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.LinkAddress;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONTokener;

import java.io.BufferedInputStream;
import java.io.ByteArrayOutputStream;
import java.io.EOFException;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.InterruptedIOException;
import java.io.OutputStream;
import java.net.Inet4Address;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.SecureRandom;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.concurrent.TimeUnit;

/** A temporary HTTP endpoint for the browser-based installer, bound to the local interface. */
final class GameWifiInstall implements AutoCloseable {
    private static final long IDLE_NANOS = TimeUnit.MINUTES.toNanos(10);
    private static final long HEADER_NANOS = TimeUnit.SECONDS.toNanos(12);
    private static final int MANIFEST_LIMIT = 4 * 1024 * 1024;
    private static final int CHUNK_LIMIT = 16 * 1024 * 1024;
    private static final int HEADER_LIMIT = 16 * 1024;

    private record Request(String method, String target, Map<String, String> headers, long length) {}
    private record Received(GameInstallPlan.Item item, long bytes, boolean written) {}

    private static final class InstallationRejected extends IOException {
        InstallationRejected(IOException cause) { super(cause.getMessage(), cause); }
    }

    private final ServerSocket listener;
    private final String authority, origin, prefix;
    private final Context context;
    private volatile boolean closed;
    private Socket active;

    private GameImport.Stage stage;
    private SaveTransfers.IncludedImport importedSaves = SaveTransfers.IncludedImport.EMPTY;
    private final Map<Integer, Received> files = new HashMap<>();
    private long activeUntil;

    GameWifiInstall(Context context) throws IOException {
        this.context = context.getApplicationContext();
        InetAddress ip = localAddress(context);
        listener = new ServerSocket();
        try {
            listener.bind(new InetSocketAddress(ip, 0), 4);
            listener.setSoTimeout(1000);
        } catch (IOException error) {
            listener.close();
            throw error;
        }
        authority = ip.getHostAddress() + ':' + listener.getLocalPort();
        origin = "http://" + authority;
        byte[] random = new byte[16];
        new SecureRandom().nextBytes(random);
        StringBuilder token = new StringBuilder("/");
        for (byte b : random) token.append(String.format(Locale.ROOT, "%02x", b & 255));
        prefix = token.append('/').toString();
    }

    String address() { return origin + prefix; }

    private static InetAddress localAddress(Context context) throws IOException {
        ConnectivityManager manager = context.getSystemService(ConnectivityManager.class);
        if (manager != null) {
            for (Network network : manager.getAllNetworks()) {
                NetworkCapabilities networkType = manager.getNetworkCapabilities(network);
                if (networkType == null || !networkType.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)
                        && !networkType.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) continue;
                LinkProperties link = manager.getLinkProperties(network);
                if (link == null) continue;
                for (LinkAddress address : link.getLinkAddresses()) {
                    InetAddress ip = address.getAddress();
                    if (ip instanceof Inet4Address && !ip.isLoopbackAddress() && !ip.isLinkLocalAddress()) return ip;
                }
            }
        }
        throw new IOException("Connect your phone to Wi-Fi, then try again.");
    }

    SaveTransfers.IncludedImport run(File target) throws IOException {
        return GameImport.install(() -> {
            activeUntil = System.nanoTime() + IDLE_NANOS;
            try {
                while (!closed && System.nanoTime() - activeUntil < 0) {
                    GameImport.checkCancelled();
                    Socket connection;
                    try {
                        connection = listener.accept();
                    } catch (SocketTimeoutException retry) {
                        continue;
                    } catch (IOException error) {
                        if (closed) break;
                        throw error;
                    }
                    try (Socket request = connection) {
                        synchronized (this) {
                            if (closed) break;
                            active = request;
                        }
                        request.setSoTimeout(4000);
                        InputStream input = new BufferedInputStream(request.getInputStream());
                        OutputStream output = request.getOutputStream();
                        try {
                            if (serve(input, output, target)) return importedSaves;
                        } catch (InstallationRejected error) {
                            throw error;
                        } catch (InterruptedIOException error) {
                            GameImport.checkCancelled();
                            if (closed) break;
                            // The request was too slow or disappeared. Keep the staging transaction
                            // available to the same browser until the inactivity timeout.
                        } catch (IOException | JSONException error) {
                            GameImport.checkCancelled();
                            try { reply(output, 400, error.getMessage(), false); }
                            catch (IOException ignored) { /* The browser disconnected. */ }
                        }
                    } finally {
                        synchronized (this) { active = null; }
                    }
                }
                if (closed) throw new InterruptedIOException("Copy cancelled.");
                throw new IOException("The Wi-Fi transfer timed out. Start a new transfer and try again.");
            } finally {
                if (stage != null) stage.close();
                close();
            }
        });
    }

    private boolean serve(InputStream input, OutputStream output, File target) throws IOException, JSONException {
        Request request = request(input);
        if (!request.target.startsWith(prefix)) {
            reply(output, 404, "Transfer link expired.", false);
            return false;
        }
        String from = request.headers.get("origin");
        if (!authority.equals(request.headers.get("host")) || (from != null && !origin.equals(from))) {
            reply(output, 403, "Open the transfer address directly in your browser.", false);
            return false;
        }

        String path = request.target.substring(prefix.length());
        if (path.isEmpty() && request.method.equals("GET") && request.length == 0) {
            try (InputStream page = context.getAssets().open("game-install.html")) {
                byte[] body = new byte[64 * 1024];
                int length = 0, count;
                while (length < body.length && (count = page.read(body, length, body.length - length)) > 0) {
                    length += count;
                }
                if (length == body.length && page.read() != -1) throw new IOException("The transfer page is too large.");
                reply(output, 200, body, length, true);
            }
            return false;
        }
        if (!request.method.equals("POST")) {
            reply(output, 405, "Method not allowed.", false);
            return false;
        }

        if (path.equals("cancel") && request.length == 0) {
            try { reply(output, 200, "Transfer canceled.", false); }
            finally { close(); }
            return false;
        }
        if (path.equals("manifest")) {
            if (stage != null) throw new IOException("A transfer is already in progress. Cancel it on the phone to start again.");
            GameInstallPlan.Plan plan = readManifest(input, request.length);
            stage = new GameImport.Stage(target, plan.bytes(), plan.bytes(), true, plan.skippedSaves());
            List<String> indices = new ArrayList<>();
            for (GameInstallPlan.Item item : plan.files()) {
                files.put(item.index(), new Received(item, 0, false));
                indices.add(Integer.toString(item.index()));
            }
            activeUntil = System.nanoTime() + IDLE_NANOS;
            reply(output, 200, plan.edition() + "\n" + String.join(",", indices), false);
            return false;
        }
        if (stage == null) {
            reply(output, 404, "Start a file transfer first.", false);
            return false;
        }
        if (path.startsWith("file?")) {
            receiveChunk(input, path.substring("file?".length()), request.length);
            activeUntil = System.nanoTime() + IDLE_NANOS;
            reply(output, 200, "OK", false);
        } else if (path.equals("finish") && request.length == 0) {
            for (Received file : files.values()) {
                if (!file.written || file.bytes != file.item.size()) throw new IOException("Some game files are still missing.");
            }
            try {
                importedSaves = stage.finish(context.getFilesDir());
            } catch (InterruptedIOException error) {
                throw error;
            } catch (IOException error) {
                try { reply(output, 422, error.getMessage(), false); }
                catch (IOException ignored) { /* The browser disconnected. */ }
                throw new InstallationRejected(error);
            }
            String message = "Installed. You can close this page and press Play on your phone.";
            if (importedSaves.imported() > 0) message += " Windows saves and progress were imported.";
            if (importedSaves.skipped() > 0) {
                message += " Some Windows saves or progress could not be imported. Keep the source and use Save Transfers to review them.";
            }
            try { reply(output, 200, message, false); }
            catch (IOException ignored) { /* The copy is active even if the browser closed. */ }
            return true;
        } else {
            reply(output, 404, "Unknown transfer request.", false);
        }
        return false;
    }

    private static GameInstallPlan.Plan readManifest(InputStream input, long length) throws JSONException, IOException {
        if (length < 2 || length > MANIFEST_LIMIT) throw new IOException("The folder listing is too large.");
        byte[] bytes = new byte[(int) length];
        long deadline = System.nanoTime() + TimeUnit.MINUTES.toNanos(1);
        InputStream limited = before(input, deadline);
        for (int consumed = 0; consumed < bytes.length;) {
            int count = limited.read(bytes, consumed, bytes.length - consumed);
            if (count < 0) throw new EOFException("The browser did not send the complete folder listing.");
            consumed += count;
        }
        JSONTokener json = new JSONTokener(StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(bytes)).toString());
        Object root = json.nextValue();
        if (!(root instanceof JSONArray listing) || json.nextClean() != 0
                || listing.length() == 0 || listing.length() > GameInstallPlan.FILE_LIMIT) {
            throw new IOException("Choose files for one Subahibi installation.");
        }
        List<GameInstallPlan.Input> files = new ArrayList<>();
        for (int i = 0; i < listing.length(); i++) {
            JSONArray entry = listing.getJSONArray(i);
            if (entry.length() != 2 || !(entry.get(0) instanceof String name)
                    || !(entry.get(1) instanceof Integer || entry.get(1) instanceof Long)) {
                throw new IOException("A file in the folder listing is invalid.");
            }
            files.add(new GameInstallPlan.Input(i, name, entry.getLong(1), false));
        }
        return GameInstallPlan.inspect(files);
    }

    private void receiveChunk(InputStream input, String query, long length) throws IOException {
        Map<String, String> parts = new HashMap<>();
        for (String pair : query.split("&", -1)) {
            String[] key = pair.split("=", 2);
            if (key.length != 2 || parts.putIfAbsent(key[0], key[1]) != null) {
                throw new IOException("The browser sent an invalid file.");
            }
        }
        String index = parts.get("index"), offset = parts.get("offset");
        if (parts.size() != 2 || index == null || !index.matches("[0-9]{1,5}")
                || offset == null || !offset.matches("[0-9]{1,12}")) {
            throw new IOException("The browser sent an invalid file.");
        }
        int id = Integer.parseInt(index);
        long position = Long.parseLong(offset);
        Received file = files.get(id);
        if (file == null || position != file.bytes || length > CHUNK_LIMIT || length > file.item.size() - position
                || (length == 0 && (file.written || file.item.size() != 0))) {
            throw new IOException("The browser and phone disagree about the file position.");
        }
        stage.write(file.item.path(), before(input, System.nanoTime() + TimeUnit.MINUTES.toNanos(2)),
                length, position, false, -1);
        files.put(id, new Received(file.item, position + length, true));
    }

    private static InputStream before(InputStream input, long deadline) {
        return new InputStream() {
            @Override public int read() throws IOException {
                if (System.nanoTime() - deadline >= 0) throw new SocketTimeoutException("Transfer request timed out.");
                return input.read();
            }

            @Override public int read(byte[] bytes, int offset, int length) throws IOException {
                if (System.nanoTime() - deadline >= 0) throw new SocketTimeoutException("Transfer request timed out.");
                return input.read(bytes, offset, length);
            }
        };
    }

    private static Request request(InputStream input) throws IOException {
        InputStream limited = before(input, System.nanoTime() + HEADER_NANOS);
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        int sequence = 0;
        final String end = "\r\n\r\n";
        while (bytes.size() < HEADER_LIMIT && sequence < end.length()) {
            int value = limited.read();
            if (value == -1) throw new EOFException("Incomplete HTTP request.");
            bytes.write(value);
            sequence = value == end.charAt(sequence) ? sequence + 1 : value == '\r' ? 1 : 0;
        }
        if (sequence != end.length()) throw new IOException("The browser request headers are too large.");
        String[] lines = new String(bytes.toByteArray(), StandardCharsets.ISO_8859_1).split("\r\n");
        String[] start = lines[0].split(" ", -1);
        if (start.length != 3 || !start[2].equals("HTTP/1.1")) throw new IOException("Unsupported browser request.");
        Map<String, String> headers = new HashMap<>();
        for (int i = 1; i < lines.length; i++) {
            String[] fields = lines[i].split(":", 2);
            if (fields.length != 2 || !fields[0].matches("[A-Za-z0-9_-]+")) throw new IOException("Invalid HTTP header.");
            String name = fields[0].toLowerCase(Locale.ROOT), value = fields[1].trim();
            if (headers.putIfAbsent(name, value) != null
                    && (name.equals("host") || name.equals("origin") || name.equals("content-length"))) {
                throw new IOException("Duplicate HTTP header.");
            }
        }
        String length = headers.get("content-length");
        if (headers.containsKey("transfer-encoding") || headers.containsKey("expect")
                || length != null && !length.matches("[0-9]{1,10}")) {
            throw new IOException("Unsupported browser request body.");
        }
        return new Request(start[0], start[1], headers, length == null ? 0 : Long.parseLong(length));
    }

    private static void reply(OutputStream output, int status, String message, boolean html) throws IOException {
        byte[] bytes = (message == null ? "The transfer failed." : message).getBytes(StandardCharsets.UTF_8);
        reply(output, status, bytes, bytes.length, html);
    }

    private static void reply(OutputStream output, int status, byte[] bytes, int length, boolean html) throws IOException {
        String reason = switch (status) {
            case 200 -> "OK";
            case 403 -> "Forbidden";
            case 404 -> "Not Found";
            case 405 -> "Method Not Allowed";
            case 422 -> "Unprocessable Content";
            default -> "Bad Request";
        };
        String headers = "HTTP/1.1 " + status + " " + reason + "\r\nContent-Type: "
                + (html ? "text/html" : "text/plain") + "; charset=utf-8\r\nContent-Length: " + length
                + "\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Content-Type-Options: nosniff"
                + "\r\nContent-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
                + "connect-src 'self'; frame-ancestors 'none'; base-uri 'none'; form-action 'none'"
                + "\r\nConnection: close\r\n\r\n";
        output.write(headers.getBytes(StandardCharsets.US_ASCII));
        output.write(bytes, 0, length);
        output.flush();
    }

    @Override
    public synchronized void close() {
        closed = true;
        try { listener.close(); } catch (IOException ignored) { /* Already closed. */ }
        if (active != null) {
            try { active.close(); } catch (IOException ignored) { /* Already closed. */ }
        }
    }
}
