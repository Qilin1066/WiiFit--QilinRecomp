package io.github.qilin1066.wiifit;

import android.content.ContentResolver;
import android.database.Cursor;
import android.net.Uri;
import android.provider.DocumentsContract;
import android.provider.DocumentsContract.Document;

import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.channels.Channels;
import java.nio.channels.FileChannel;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.function.LongConsumer;

final class DocumentTree {
    static final class Entry {
        final String id, name;
        final boolean folder;
        final long size;  // as the provider tells it, -1 if it doesn't

        Entry(String id, String name, boolean folder, long size) {
            this.id = id;
            this.name = name;
            this.folder = folder;
            this.size = size;
        }
    }

    private DocumentTree() {}

    static List<Entry> children(ContentResolver resolver, Uri tree, String parent, boolean ignoreHidden) throws IOException {
        List<Entry> entries = new ArrayList<>();
        Set<String> names = new HashSet<>();
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        String[] columns = { Document.COLUMN_DOCUMENT_ID, Document.COLUMN_DISPLAY_NAME, Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE };
        try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
            if (cursor == null) throw new IOException("Cannot read the chosen folder.");
            while (cursor.moveToNext()) {
                String id = cursor.getString(0), name = cursor.getString(1), mime = cursor.getString(2);
                if (ignoreHidden && name != null && name.startsWith(".") && !name.equals(".") && !name.equals("..")) continue;
                if (id == null || id.isEmpty() || mime == null || mime.isEmpty() || name == null || name.isEmpty() ||
                    name.equals(".") || name.equals("..") || name.contains("/") || name.contains("\\"))
                    throw new IOException("The chosen folder contains an invalid file or directory entry.");
                if (!names.add(name)) throw new IOException("The chosen folder contains duplicate entries named " + name + ".");
                entries.add(new Entry(id, name, Document.MIME_TYPE_DIR.equals(mime), cursor.isNull(3) ? -1 : cursor.getLong(3)));
            }
        }
        return entries;
    }

    static long copy(ContentResolver resolver, Uri tree, String parent, File target, long copied, boolean ignoreHidden,
                     long interval, LongConsumer progress) throws IOException {
        return copy(resolver, tree, parent, target, copied, ignoreHidden, interval, progress, Set.of());
    }

    // The same, leaving out the folders whose document ids are in `skip` (copied later, on their own).
    static long copy(ContentResolver resolver, Uri tree, String parent, File target, long copied, boolean ignoreHidden,
                     long interval, LongConsumer progress, Set<String> skip) throws IOException {
        return copy(resolver, tree, parent, target, copied, ignoreHidden, interval, progress, new HashSet<>(), new byte[1024 * 1024], skip);
    }

    // The bytes of every file under a folder (its documents' sizes; one whose size the provider doesn't
    // tell counts 0), and a loop refused as copy refuses it.
    static long size(ContentResolver resolver, Uri tree, String parent) throws IOException {
        return size(resolver, tree, parent, new HashSet<>());
    }

    private static long size(ContentResolver resolver, Uri tree, String parent, Set<String> ancestors) throws IOException {
        if (!ancestors.add(parent)) throw new IOException("The chosen folder contains a directory loop.");
        long total = 0;
        Uri children = DocumentsContract.buildChildDocumentsUriUsingTree(tree, parent);
        String[] columns = { Document.COLUMN_DOCUMENT_ID, Document.COLUMN_MIME_TYPE, Document.COLUMN_SIZE, Document.COLUMN_DISPLAY_NAME };
        try (Cursor cursor = resolver.query(children, columns, null, null, null)) {
            if (cursor == null) throw new IOException("Cannot read the chosen folder.");
            while (cursor.moveToNext()) {
                String id = cursor.getString(0), mime = cursor.getString(1), name = cursor.getString(3);
                if (id == null || (name != null && name.startsWith("."))) continue;
                if (Document.MIME_TYPE_DIR.equals(mime)) total += size(resolver, tree, id, ancestors);
                else if (!cursor.isNull(2)) total += Math.max(0, cursor.getLong(2));
            }
        } finally {
            ancestors.remove(parent);
        }
        return total;
    }

    // The child folder named `name` (as the disc has it: exactly), or null.
    static Entry folder(ContentResolver resolver, Uri tree, String parent, String name) throws IOException {
        for (Entry entry : children(resolver, tree, parent, true))
            if (entry.folder && entry.name.equals(name)) return entry;
        return null;
    }

    private static long copy(ContentResolver resolver, Uri tree, String parent, File target, long copied, boolean ignoreHidden,
                             long interval, LongConsumer progress, Set<String> ancestors, byte[] buffer, Set<String> skip) throws IOException {
        if (!ancestors.add(parent)) throw new IOException("The chosen folder contains a directory loop.");
        try {
            Files.createDirectory(target.toPath());
            for (Entry entry : children(resolver, tree, parent, ignoreHidden)) {
                File output = new File(target, entry.name);
                if (entry.folder && skip.contains(entry.id)) continue;
                if (entry.folder) {
                    copied = copy(resolver, tree, entry.id, output, copied, ignoreHidden, interval, progress, ancestors, buffer, skip);
                    continue;
                }
                Uri document = DocumentsContract.buildDocumentUriUsingTree(tree, entry.id);
                try (InputStream input = resolver.openInputStream(document)) {
                    if (input == null) throw new IOException("Cannot open " + entry.name + ".");
                    // Every byte the provider says the file has (one that ended its stream early, a USB drive
                    // pulled or a cloud provider's dropped download, left a short file the import took as
                    // whole), and on the flash before the copy counts as done (a power cut left empty files).
                    try (FileChannel channel = FileChannel.open(output.toPath(), StandardOpenOption.CREATE_NEW, StandardOpenOption.WRITE);
                         OutputStream stream = Channels.newOutputStream(channel)) {
                        long written = 0;
                        for (int size; (size = input.read(buffer)) != -1;) {
                            stream.write(buffer, 0, size);
                            written += size;
                            long before = copied / interval;
                            copied += size;
                            if (copied / interval != before) progress.accept(copied);
                        }
                        if (entry.size >= 0 && written != entry.size)
                            throw new IOException(entry.name + " was cut short while copying (" + written + " of " + entry.size +
                                                  " bytes): copy the folder again.");
                        channel.force(true);
                    }
                }
            }
            return copied;
        } finally {
            ancestors.remove(parent);
        }
    }
}
