// SPDX-License-Identifier: GPL-3.0-or-later
package com.darkmatter.openq4;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.InterruptedIOException;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;

/**
 * Copies The Awakening's q4xbase folder, picked through the system folder picker, next to q4base in the
 * game data folder. The expansion is mixed loose files and .pk4 packs, so unlike {@link RetailImport} nothing
 * is checked against a checksum list: the engine itself decides whether the content is complete.
 */
final class AwakeningImport {
    enum Code { NOT_FOUND, UNREADABLE, LIMIT, INVALID_NAME, NO_SPACE, DESTINATION, COPY_FAILED }

    static final class Failure extends IOException {
        final Code code;
        final String name;
        Failure(Code code, String name, Throwable cause) {
            super("Awakening import " + code + ": " + name, cause);
            this.code = code;
            this.name = name;
        }
    }

    static final class Result {
        final int copied, reused;
        final long bytes;
        Result(int copied, int reused, long bytes) {
            this.copied = copied;
            this.reused = reused;
            this.bytes = bytes;
        }
    }

    interface Progress {
        void update(int done, int files, long bytes);
    }

    private static final int MAX_FILES = 20000, MAX_DEPTH = 10;
    private static final long MAX_BYTES = 32L * 1024 * 1024 * 1024;
    private static final String[] COLUMNS = {
        DocumentsContract.Document.COLUMN_DOCUMENT_ID,
        DocumentsContract.Document.COLUMN_DISPLAY_NAME,
        DocumentsContract.Document.COLUMN_MIME_TYPE,
        DocumentsContract.Document.COLUMN_SIZE
    };

    private static final class Item {
        final String id;
        final String path;
        final long bytes;
        Item(String id, String path, long bytes) {
            this.id = id;
            this.path = path;
            this.bytes = bytes;
        }
    }

    private AwakeningImport() {}

    /** The expansion's original game code is never loaded by openQ4, so it is not worth copying. */
    private static boolean ignored(String name) {
        String lower = name.toLowerCase(Locale.ROOT);
        return lower.endsWith(".dll") || lower.endsWith(".so") || lower.endsWith(".dylib");
    }

    private static boolean validName(String name) {
        if (name == null || name.isEmpty() || name.length() > 255 || name.equals(".") || name.equals("..")) return false;
        for (int i = 0; i < name.length(); i++) {
            char c = name.charAt(i);
            if (c < 32 || c == '/' || c == '\\' || c == ':') return false;
        }
        return true;
    }

    private static void checkCancelled() throws InterruptedIOException {
        if (Thread.currentThread().isInterrupted()) throw new InterruptedIOException("Awakening import cancelled");
    }

    private static String displayName(ContentResolver resolver, Uri tree, String id) throws IOException {
        Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, id);
        try (Cursor cursor = resolver.query(document, new String[] { DocumentsContract.Document.COLUMN_DISPLAY_NAME }, null, null, null)) {
            if (cursor == null || !cursor.moveToFirst()) throw new Failure(Code.UNREADABLE, "", null);
            return cursor.getString(0);
        } catch (RuntimeException error) {
            throw new Failure(Code.UNREADABLE, "", error);
        }
    }

    private static void walk(ContentResolver resolver, Uri tree, String directory, String prefix, int depth,
                             List<Item> out, long[] total, String[] foundQ4x, boolean top) throws IOException {
        checkCancelled();
        if (depth > MAX_DEPTH) throw new Failure(Code.LIMIT, prefix, null);
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, directory);
        List<String[]> directories = new ArrayList<>();
        try (Cursor cursor = resolver.query(children, COLUMNS, null, null, null)) {
            if (cursor == null) throw new Failure(Code.UNREADABLE, prefix, null);
            while (cursor.moveToNext()) {
                checkCancelled();
                String id = cursor.getString(0), name = cursor.getString(1), type = cursor.getString(2);
                if (id == null) throw new Failure(Code.UNREADABLE, prefix, null);
                if (top && foundQ4x != null && DocumentsContract.Document.MIME_TYPE_DIR.equals(type)
                        && "q4xbase".equalsIgnoreCase(name)) {
                    foundQ4x[0] = id;
                }
                if (foundQ4x != null) continue;
                if (!validName(name)) throw new Failure(Code.INVALID_NAME, name, null);
                if (DocumentsContract.Document.MIME_TYPE_DIR.equals(type)) {
                    directories.add(new String[] { id, name });
                } else if (!ignored(name)) {
                    long bytes = cursor.isNull(3) ? -1 : cursor.getLong(3);
                    if (out.size() >= MAX_FILES || (bytes > 0 && bytes > MAX_BYTES - total[0])) throw new Failure(Code.LIMIT, name, null);
                    if (bytes > 0) total[0] += bytes;
                    out.add(new Item(id, prefix + name, bytes));
                }
            }
        } catch (RuntimeException error) {
            throw new Failure(Code.UNREADABLE, prefix, error);
        }
        for (String[] sub : directories) {
            walk(resolver, tree, sub[0], prefix + sub[1] + "/", depth + 1, out, total, null, false);
        }
    }

    /**
     * @param tree the folder the player picked: q4xbase itself, or a folder holding it
     * @param root the game data folder (the one that holds q4base)
     */
    static Result run(ContentResolver resolver, Uri tree, File root, Progress progress) throws IOException {
        if (tree == null || root == null) throw new Failure(Code.UNREADABLE, "", null);
        String treeId = DocumentsContract.getTreeDocumentId(tree);
        String base;
        if ("q4xbase".equalsIgnoreCase(displayName(resolver, tree, treeId))) {
            base = treeId;
        } else {
            String[] found = new String[1];
            walk(resolver, tree, treeId, "", 0, new ArrayList<>(), new long[1], found, true);
            if (found[0] == null) throw new Failure(Code.NOT_FOUND, "", null);
            base = found[0];
        }

        List<Item> items = new ArrayList<>();
        long[] total = new long[1];
        walk(resolver, tree, base, "", 0, items, total, null, false);
        if (items.isEmpty()) throw new Failure(Code.NOT_FOUND, "", null);

        File canonicalRoot = root.getCanonicalFile();
        File destination = new File(canonicalRoot, "q4xbase");
        if (!destination.isDirectory() && !destination.mkdirs()) throw new Failure(Code.DESTINATION, "q4xbase", null);
        String destinationPath = destination.getCanonicalPath() + File.separator;

        long needed = 0;
        for (Item item : items) {
            File target = new File(destination, item.path);
            if (!(target.isFile() && item.bytes >= 0 && target.length() == item.bytes)) needed += Math.max(item.bytes, 0);
        }
        if (needed > canonicalRoot.getUsableSpace()) throw new Failure(Code.NO_SPACE, "q4xbase", null);

        int copied = 0, reused = 0, done = 0;
        long bytes = 0;
        byte[] buffer = new byte[65536];
        for (Item item : items) {
            checkCancelled();
            File target = new File(destination, item.path);
            // Names were checked one by one; this guards the joined path as well.
            if (!target.getCanonicalPath().startsWith(destinationPath)) throw new Failure(Code.INVALID_NAME, item.path, null);
            if (target.isFile() && item.bytes >= 0 && target.length() == item.bytes) {
                reused++;
                done++;
                if (progress != null) progress.update(done, items.size(), bytes);
                continue;
            }
            File parent = target.getParentFile();
            if (!parent.isDirectory() && !parent.mkdirs()) throw new Failure(Code.DESTINATION, item.path, null);
            File partial = new File(parent, target.getName() + ".part");
            Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, item.id);
            try (InputStream input = resolver.openInputStream(document)) {
                if (input == null) throw new Failure(Code.UNREADABLE, item.path, null);
                try (FileOutputStream output = new FileOutputStream(partial)) {
                    int count;
                    long written = 0;
                    while ((count = input.read(buffer)) != -1) {
                        checkCancelled();
                        output.write(buffer, 0, count);
                        written += count;
                        bytes += count;
                        if (progress != null && written % (4L << 20) < count) progress.update(done, items.size(), bytes);
                    }
                    output.getFD().sync();
                }
            } catch (InterruptedIOException cancelled) {
                partial.delete();
                throw cancelled;
            } catch (Failure failure) {
                partial.delete();
                throw failure;
            } catch (IOException | RuntimeException error) {
                partial.delete();
                if (destination.getUsableSpace() < 1L << 20) throw new Failure(Code.NO_SPACE, item.path, error);
                throw new Failure(Code.COPY_FAILED, item.path, error);
            }
            if (target.exists() && !target.delete()) {
                partial.delete();
                throw new Failure(Code.DESTINATION, item.path, null);
            }
            if (!partial.renameTo(target)) {
                partial.delete();
                throw new Failure(Code.DESTINATION, item.path, null);
            }
            copied++;
            done++;
            if (progress != null) progress.update(done, items.size(), bytes);
        }
        return new Result(copied, reused, bytes);
    }
}
