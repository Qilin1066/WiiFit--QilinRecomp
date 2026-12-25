package io.github.qilin1066.wiifit;

import android.app.ActivityManager;
import android.content.Context;
import android.os.SystemClock;
import android.util.Log;
import java.io.BufferedInputStream;
import java.io.File;
import java.io.IOException;
import java.nio.channels.FileChannel;
import java.nio.channels.FileLock;
import java.nio.channels.OverlappingFileLockException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.FileVisitResult;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.SimpleFileVisitor;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.stream.Collectors;
import java.util.stream.Stream;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

final class DeviceBuild {
    // The CPU the app's libraries were installed for: ARM64 on a phone, x86_64 in CI's emulator
    // (the self-test APK). Everything the build compiles and links is for that CPU.
    private static final boolean X86_64 = System.getProperty("os.arch", "").contains("x86_64");
    private static final String TRIPLE = X86_64 ? "x86_64-linux-android" : "aarch64-linux-android";
    private static final String PLATFORM = TRIPLE + "33";

    private DeviceBuild() {}

    // What a build or a disc copy is doing, for the screen and the notification (BuildService): a
    // line for the player and, where it can be measured, how far along it is (done of total; total
    // 0 when it can't). Called from the build's threads, the compilers' too.
    interface Progress {
        void step(String text, long done, long total);

        default void say(String text) { step(text, 0, 0); }
    }

    // A cancelled build or copy (BuildService's Cancel interrupts its thread) stops at its next
    // check: between files, between compiles, between the compiler kit's entries.
    static void stopIfCancelled() throws InterruptedException {
        if (Thread.interrupted()) throw new InterruptedException("Cancelled");
    }

    // The free space in a folder's storage, with what Android can free there: other apps' cached data
    // counts as taken, and a copy or build that fits once it is cleared was refused.
    static long roomIn(Context context, File folder) {
        long free = folder.getUsableSpace();
        android.os.storage.StorageManager storage = context.getSystemService(android.os.storage.StorageManager.class);
        if (storage == null) return free;
        try {
            return Math.max(free, storage.getAllocatableBytes(storage.getUuidForPath(folder)));
        } catch (IOException | RuntimeException e) {
            Log.w("QilinImport", "Cannot ask what storage can be freed", e);
            return free;
        }
    }

    // And that much freed now, where the space isn't there yet. (Android refusing it isn't the end:
    // what is short is said by the copy itself, when it comes to it.)
    static void makeRoom(Context context, File folder, long needed) {
        if (folder.getUsableSpace() >= needed) return;
        android.os.storage.StorageManager storage = context.getSystemService(android.os.storage.StorageManager.class);
        if (storage == null) return;
        try {
            storage.allocateBytes(storage.getUuidForPath(folder), needed);
        } catch (IOException | RuntimeException e) {
            Log.w("QilinImport", "Android didn't free the space", e);
        }
    }

    // A game's disc copy and its build taken off the device, gigabytes; its saves (files/qilin/<game>)
    // stay.
    static void removeGame(Context context, String game, File original) throws IOException, InterruptedException {
        withBuildLock(root(context), () -> {
            Path alternate = imagePath(original, "1:");
            clearTree(original.toPath());
            clearTree(alternate);
            removeIfEmpty(alternate.getParent());
            clearTree(work(context, game));
        });
    }

    static File tool(Context context, String name) {
        return new File(context.getApplicationInfo().nativeLibraryDir, "lib" + name + ".so");
    }

    static boolean installed(Context context) { return context.getPackageName().endsWith(".device"); }

    // A game runs in a process of its own (GameActivity's, ":game", in every kind of APK), which ends
    // itself when the game's screen closes. Before a game starts, the last game's process, should it
    // still be ending, is waited for, and ended if it lingers: a game's library is only ever loaded
    // into a new process, never beside another game's, and SDL never starts twice in one process.
    // The wait outlasts the game's own (GameActivity.EXIT_WAIT_MS, then SDL's 1 s), so that a game
    // ending normally is never cut off. False if it would not end.
    static boolean endGameProcess(Context context) throws InterruptedException {
        ActivityManager manager = context.getSystemService(ActivityManager.class);
        String name = context.getPackageName() + ":game";
        long deadline = SystemClock.uptimeMillis() + GameActivity.EXIT_WAIT_MS + 3000;
        boolean ended = false;
        for (;;) {
            int pid = 0;
            List<ActivityManager.RunningAppProcessInfo> processes = manager.getRunningAppProcesses();
            if (processes != null)
                for (ActivityManager.RunningAppProcessInfo process : processes)
                    if (name.equals(process.processName)) pid = process.pid;
            if (pid == 0) return true;
            if (SystemClock.uptimeMillis() >= deadline) {
                if (ended) return false;
                android.os.Process.killProcess(pid);
                ended = true;
                deadline = SystemClock.uptimeMillis() + 3000;
            }
            Thread.sleep(50);
        }
    }

    static File log(Context context) { return new File(context.getFilesDir(), "device-build.log"); }

    // The compiler kit, the build lock and the self-test, which the games share.
    private static Path root(Context context) {
        return context.getDir("recompile", Context.MODE_PRIVATE).toPath();
    }

    // One game's build: its library, its receipt and its disc selection (DeviceRecipe.games).
    private static Path work(Context context, String game) throws IOException {
        if (!DeviceRecipe.games(context).contains(game)) throw new IOException("Unknown game " + game + ".");
        return Files.createDirectories(root(context).resolve("games").resolve(game));
    }

    static File library(Context context, String game) {
        return root(context).resolve("games").resolve(game).resolve("libmain.so").toFile();
    }

    private static String kitId(Context context) {
        File apk = new File(context.getApplicationInfo().sourceDir);
        return apk.getPath() + ":" + apk.length() + ":" + apk.lastModified();
    }

    private static String inputId(Context context, String game) throws IOException {
        String selection = imageSelection(context, game);
        String apk = kitId(context);
        if (!selection.isEmpty()) apk += ":" + selection;
        File disc = DeviceRecipe.identityFile(context, game);
        return apk + ":" + disc.length() + ":" + disc.lastModified();
    }

    private static String readText(Path file) throws IOException {
        return new String(Files.readAllBytes(file), StandardCharsets.UTF_8);
    }

    private static void writeText(Path file, String contents) throws IOException {
        Files.write(file, contents.getBytes(StandardCharsets.UTF_8));
    }

    static boolean ready(Context context, String game) {
        if (!installed(context)) return true;
        try {
            return DeviceRecipe.identityFile(context, game).exists() &&
                   Durable.whole(library(context, game).toPath(), work(context, game).resolve("complete"), inputId(context, game));
        } catch (IOException e) {
            return false;
        }
    }

    private static boolean kitComplete(Path kit) {
        return presentFile(kit.resolve("runtime.a")) && presentFile(kit.resolve("builtins.a")) &&
               presentFile(kit.resolve("sysroot/usr/lib").resolve(TRIPLE).resolve("33/crtbegin_so.o")) &&
               Files.isDirectory(kit.resolve("sysroot/usr/include/c++/v1")) &&
               Files.isDirectory(kit.resolve("clang/include")) && Files.isDirectory(kit.resolve("include"));
    }

    private static boolean presentFile(Path path) {
        File file = path.toFile();
        return file.isFile() && file.length() > 0;
    }

    private static void unpack(Context context, Path kit) throws IOException, InterruptedException {
        Path marker = kit.resolve("apk-version");
        String version = kitId(context);
        if (presentFile(marker) && readText(marker).equals(version) && kitComplete(kit)) return;
        // An interrupted extraction or an APK update can leave files the new kit no longer supplies.
        clearTree(kit);
        try (ZipInputStream zip = new ZipInputStream(new BufferedInputStream(
                context.getAssets().open("device-kit.zip")))) {
            for (ZipEntry entry = zip.getNextEntry(); entry != null; entry = zip.getNextEntry()) {
                stopIfCancelled();  // (without its marker the kit is unpacked again next time)
                Path output = kit.resolve(entry.getName()).normalize();
                if (!output.startsWith(kit) || output.equals(marker) || output.equals(kit))
                    throw new IOException("Invalid path in the compiler kit");
                if (entry.isDirectory()) Files.createDirectories(output);
                else {
                    Files.createDirectories(output.getParent());
                    Files.copy(zip, output, StandardCopyOption.REPLACE_EXISTING);
                }
            }
        }
        if (!kitComplete(kit)) throw new IOException("The compiler kit is incomplete. Reinstall the app.");
        writeText(marker, version);
    }

    static void run(Context context, Path directory, String stage, List<String> args)
            throws IOException, InterruptedException {
        int code = start(context, directory, stage, args, null);
        if (code == Durable.KILLED)
            throw new Durable.Killed(stage + " was ended by Android because the device ran short of memory. Close your other apps, then "
                + "start the build again: it goes on where it stopped.");
        if (code != 0) throw new IOException(stage + " failed (" + code + "). See the build log.");
    }

    // As run, for the long steps beside the compilers: one that Android ends for want of memory is started again (Durable).
    // `into`: the folder it writes its files to, or null.
    static void runAgain(Context context, Path directory, String stage, List<String> args, Path into)
            throws IOException, InterruptedException {
        Durable.again(stage, into, line -> appendLog(context, line), () -> run(context, directory, stage, args));
    }

    static synchronized void appendLog(Context context, String text) throws IOException {
        Files.write(log(context).toPath(), text.getBytes(StandardCharsets.UTF_8),
            StandardOpenOption.CREATE, StandardOpenOption.APPEND);
    }

    // A program's exit code, its output appended to the build log, or written to `output` if given.
    static int start(Context context, Path directory, String stage, List<String> args, File output)
            throws IOException, InterruptedException {
        return start(context, directory, stage, args, output, log(context));
    }

    // The same with the program's messages in a log of its own (`programLog`): compilers running at
    // once each have one, copied into the build log whole when they end, so that their lines don't
    // interleave there.
    static int start(Context context, Path directory, String stage, List<String> args, File output, File programLog)
            throws IOException, InterruptedException {
        // The self-test APK runs each program under its tracer (selftest-trace.c): a call the system
        // call filter refuses is named in the log.
        File tracer = tool(context, "qilin_trace");
        if (BuildConfig.DEBUG && tracer.exists()) {
            List<String> traced = new ArrayList<>(args);
            traced.add(0, tracer.getPath());
            args = traced;
        }
        ProcessBuilder process = new ProcessBuilder(args);
        process.directory(directory.toFile());
        process.environment().put("TMPDIR", directory.toString());
        // An app has no home folder; zig's compiler wants one, and its caches, somewhere it can write.
        String home = context.getFilesDir().getPath();
        process.environment().put("HOME", home);
        process.environment().put("ZIG_GLOBAL_CACHE_DIR", home + "/zig-cache");
        process.environment().put("ZIG_LOCAL_CACHE_DIR", home + "/zig-cache");
        // Output kept in a file (identify's JSON) gets standard output alone: a warning on standard error
        // went into the JSON, which then couldn't be read ("could not read the folder"). It goes to the log.
        if (output != null) {
            process.redirectOutput(ProcessBuilder.Redirect.to(output));
            process.redirectError(ProcessBuilder.Redirect.appendTo(programLog));
        } else {
            process.redirectErrorStream(true);
            process.redirectOutput(ProcessBuilder.Redirect.appendTo(programLog));
        }
        if (programLog.equals(log(context))) appendLog(context, "\n" + stage + "\n");
        Process child;
        try {
            child = process.start();
        } catch (IOException e) {
            throw new IOException(stage + " could not start: " + e.getMessage(), e);
        }
        try {
            return child.waitFor();
        } catch (InterruptedException e) {
            child.destroyForcibly();
            // Keep the job directory and lock until the native process has actually stopped.
            for (;;) {
                try {
                    child.waitFor();
                    break;
                } catch (InterruptedException repeated) {
                    e.addSuppressed(repeated);
                }
            }
            Thread.currentThread().interrupt();
            throw e;
        }
    }

    interface LockedOperation {
        void run() throws IOException, InterruptedException;
    }

    private static void withBuildLock(Path root, LockedOperation operation) throws IOException, InterruptedException {
        try (FileChannel channel = FileChannel.open(root.resolve("build.lock"),
                StandardOpenOption.CREATE, StandardOpenOption.WRITE);
             FileLock lock = channel.tryLock()) {
            if (lock == null) throw new IOException("A build or game import is already running.");
            operation.run();
        } catch (OverlappingFileLockException e) {
            throw new IOException("A build or game import is already running.", e);
        }
    }

    private static String imageSelection(Context context, String game) throws IOException {
        try {
            String selection = readText(work(context, game).resolve("image-selection"));
            if (!selection.matches("[01]:[0-9a-f-]{36}")) throw new IOException("Invalid imported game selection.");
            return selection;
        } catch (NoSuchFileException e) {
            return "";  // An image installed before imports used two destinations.
        }
    }

    private static Path imagePath(File original, String selection) {
        Path primary = original.toPath();
        return selection.startsWith("1:") ? primary.resolveSibling(".qilin-alternate").resolve(primary.getFileName()) : primary;
    }

    static File importedImage(Context context, String game, File original) {
        try {
            return imagePath(original, imageSelection(context, game)).toFile();
        } catch (IOException e) {
            Log.w("QilinImport", "Cannot read the imported game selection", e);
            return root(context).resolve("unavailable-image").toFile();
        }
    }

    interface ImportCopy {
        void copy(File temporary) throws IOException, InterruptedException;
    }

    // Copies the player's extracted disc into incoming (a new folder) and returns its game folder (the
    // one holding sys and files: incoming or the DATA folder in it).
    interface DiscCopy {
        File copy(File incoming) throws IOException, InterruptedException;
    }

    // Where a game's copied disc goes (LauncherActivity), beside incoming.
    interface Destination {
        File of(String game);
    }

    // The disc the player chose: copied to incoming, told which game it is (DeviceRecipe.gameOf, as
    // the desktop launcher tells) and moved to that game's place, replacing that game's earlier disc
    // only. A personal APK's disc is its own game's. Returns the game.
    static String importDisc(Context context, File incoming, Destination destination, String stagingName, DiscCopy copy)
            throws IOException, InterruptedException {
        Path root = root(context);
        String[] game = new String[1];
        withBuildLock(root, () -> {
            clearTree(incoming.toPath());
            try {
                File folder = copy.copy(incoming);
                game[0] = installed(context) ? DeviceRecipe.gameOf(context, root, folder) : DeviceRecipe.games(context).get(0);
                importLocked(context, game[0], destination.of(game[0]), stagingName,
                    staged -> Files.move(incoming.toPath(), staged.toPath(), StandardCopyOption.ATOMIC_MOVE));
            } finally {
                try {
                    clearTree(incoming.toPath());
                } catch (IOException e) {
                    Log.w("QilinImport", "Cannot remove the incoming game copy", e);
                }
            }
        });
        return game[0];
    }

    // Which game a disc copy is, before the rest of it is copied (LauncherActivity: its sys folder and an
    // empty files folder are enough for qilin identify): a wrong disc is refused in seconds, not after
    // minutes of copying gigabytes, nor with "no space" on a phone that couldn't hold it. Nothing for a
    // personal APK, whose disc is its own game's. Called inside importDisc's copy (its lock held).
    static void identifyEarly(Context context, File disc) throws IOException, InterruptedException {
        if (installed(context)) DeviceRecipe.gameOf(context, root(context), disc);
    }

    // An earlier version of this app kept one disc copy and one build at the top of these folders:
    // 0.2.0's Wii Fit app (its application id is this app's, app/build.gradle), or this app when
    // it held one game at a time, which wrote the copy's game in it (DeviceRecipe.recordedGame). The
    // copy becomes that game's (without a record, the first game's: the Wii Fit app's; a personal
    // APK's, its own game's). The build is redone anyway (an update changes kitId); the saves are the
    // game's own (files/qilin/<game>) and stay where they are.
    // A disc copy the app was closed in the middle of (swiped away, the phone restarted): its partial
    // copy, gigabytes, stayed until that game's next import. Cleared at the app's start, when no
    // import holds the lock: incoming, each game's staging folders, and an earlier one-game version's
    // (beside oldOriginal, which no import uses now: they stayed for good), with an alternate folder
    // left empty.
    static void clearInterruptedImports(Context context, File incoming, String stagingName, Destination destination,
                                        File oldOriginal, File... leftovers) {
        try {
            withBuildLock(root(context), () -> {
                clearTree(incoming.toPath());
                // (A disc image's copy and its half-unpacked folder, LauncherActivity.incomingImage's.)
                for (File leftover : leftovers) clearTree(leftover.toPath());
                List<File> originals = new ArrayList<>();
                originals.add(oldOriginal);
                for (String game : DeviceRecipe.games(context)) originals.add(destination.of(game));
                for (File original : originals) {
                    Path alternate = imagePath(original, "1:");
                    clearTree(original.toPath().resolveSibling(stagingName));
                    clearTree(alternate.resolveSibling(stagingName));
                    removeIfEmpty(alternate.getParent());
                }
            });
        } catch (IOException | InterruptedException | RuntimeException e) {
            Log.w("QilinImport", "An interrupted import's copy wasn't cleared now", e);
        }
    }

    static void adoptSingleGameInstall(Context context, File oldOriginal, Destination destination) {
        Path root = root(context);
        Path selection = root.resolve("image-selection");
        Path[] discs = { oldOriginal.toPath(), imagePath(oldOriginal, "1:") };
        boolean found = Files.exists(selection, LinkOption.NOFOLLOW_LINKS);
        for (Path disc : discs) found |= Files.exists(disc, LinkOption.NOFOLLOW_LINKS);
        if (!found) return;
        try {
            withBuildLock(root, () -> {
                String selected = "";
                if (Files.exists(selection, LinkOption.NOFOLLOW_LINKS)) {
                    selected = readText(selection);
                    if (!selected.matches("[01]:[0-9a-f-]{36}")) selected = "";
                }
                // The copy in use names the game; the other copy, if any, is a leftover of an
                // import and goes with it.
                File inUse = imagePath(oldOriginal, selected).toFile();
                String game = DeviceRecipe.recordedGame(inUse);
                if (game == null || !DeviceRecipe.games(context).contains(game)) {
                    // No record (0.2.0's Wii Fit app didn't tell discs apart when they were copied in): the
                    // disc check says which game it is, as for a disc added now, so a Wii Fit Plus disc put in
                    // the Wii Fit app is Wii Fit Plus's (README); the first game's if it can't tell.
                    game = DeviceRecipe.games(context).get(0);
                    if (installed(context)) {
                        File data = new File(inUse, "DATA");
                        File disc = new File(data, "sys/main.dol").isFile() ? data : inUse;
                        try {
                            if (new File(disc, "sys/main.dol").isFile()) game = DeviceRecipe.gameOf(context, root, disc);
                        } catch (IOException e) {
                            Log.w("QilinImport", "The earlier copy's game couldn't be told: taken as " + game, e);
                        }
                    }
                }
                Path work = work(context, game);
                File newOriginal = destination.of(game);
                Path[] moved = { newOriginal.toPath(), imagePath(newOriginal, "1:") };
                for (int i = 0; i < discs.length; ++i) {
                    if (Files.notExists(discs[i], LinkOption.NOFOLLOW_LINKS)) continue;
                    Files.createDirectories(moved[i].getParent());
                    clearTree(moved[i]);
                    Files.move(discs[i], moved[i], StandardCopyOption.ATOMIC_MOVE);
                    DeviceRecipe.forgetRecordedGame(moved[i].toFile());
                }
                if (Files.exists(selection, LinkOption.NOFOLLOW_LINKS))
                    Files.move(selection, work.resolve("image-selection"), StandardCopyOption.ATOMIC_MOVE,
                        StandardCopyOption.REPLACE_EXISTING);
                Files.deleteIfExists(root.resolve("complete"));
                Files.deleteIfExists(root.resolve("libmain.so"));
                clearTree(root.resolve("job"));
            });
        } catch (IOException | InterruptedException e) {
            Log.w("QilinImport", "Cannot take over the earlier app's game copy", e);
        }
    }

    private static void importLocked(Context context, String game, File original, String stagingName, ImportCopy copy)
            throws IOException, InterruptedException {
        Path root = work(context, game);
        String selection = imageSelection(context, game);
        Path active = imagePath(original, selection);
        String nextSelection = (selection.startsWith("1:") ? "0:" : "1:") + UUID.randomUUID();
        Path next = imagePath(original, nextSelection);
        Path staged = next.resolveSibling(stagingName);
        Path receipt = root.resolve("image-selection.pending");
        Files.createDirectories(next.getParent());
        clearTree(staged);
        clearTree(next);

        boolean copied = false;
        try {
            copy.copy(staged.toFile());
            if (!Files.isDirectory(staged) && !presentFile(staged))
                throw new IOException("The game copy is empty or missing.");
            Durable.force(staged);  // (the copy it replaces goes right after)
            Files.move(staged, next, StandardCopyOption.ATOMIC_MOVE);
            copied = true;
            writeText(receipt, nextSelection);
            Durable.force(receipt);
            Files.move(receipt, root.resolve("image-selection"), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
        } catch (IOException | InterruptedException | RuntimeException error) {
            discardFailedImport(staged, error);
            discardFailedImport(receipt, error);
            if (copied) discardFailedImport(next, error);
            throw error;
        }
        try {
            clearTree(active);
        } catch (IOException e) {
            Log.w("QilinImport", "Cannot remove the previous game copy", e);
        }
    }

    private static void discardFailedImport(Path file, Exception failure) {
        try {
            clearTree(file);
        } catch (IOException error) {
            failure.addSuppressed(error);
        }
    }

    static void build(Context context, String game, Progress progress) throws IOException, InterruptedException {
        withBuildLock(root(context), () -> {
            if (!ready(context, game)) buildLocked(context, game, progress);
        });
    }

    private static void removeIfEmpty(Path directory) throws IOException {
        if (!Files.isDirectory(directory, LinkOption.NOFOLLOW_LINKS)) return;
        try (Stream<Path> entries = Files.list(directory)) {
            if (entries.findAny().isPresent()) return;
        }
        Files.deleteIfExists(directory);
    }

    private static void clearTree(Path root) throws IOException {
        if (Files.notExists(root, LinkOption.NOFOLLOW_LINKS)) return;
        Files.walkFileTree(root, new SimpleFileVisitor<Path>() {
            @Override public FileVisitResult visitFile(Path file, BasicFileAttributes attributes) throws IOException {
                Files.delete(file);
                return FileVisitResult.CONTINUE;
            }

            @Override public FileVisitResult postVisitDirectory(Path directory, IOException error) throws IOException {
                if (error != null) throw error;
                Files.delete(directory);
                return FileVisitResult.CONTINUE;
            }
        });
    }

    private static final class BuildJob implements AutoCloseable {
        private final Path stage;

        BuildJob(Path stage) throws IOException {
            clearTree(stage);
            this.stage = Files.createDirectory(stage);
        }

        @Override public void close() throws IOException {
            clearTree(stage);
        }
    }

    // How many compilers run at once: one per core, as free memory allows (a lifted file's compiler
    // takes up to about 1 GB at -O2; MEMORY_PER_JOB leaves room), at most MAX_JOBS (a phone's small
    // cores and its heat gain little past that), at least one. Memory short already (the system says
    // so), one.
    private static final long MEMORY_PER_JOB = 1536L << 20;
    private static final int MAX_JOBS = 6;
    private static final long MIN_FREE_SPACE = 3L << 30;

    static int compileJobs(Context context) {
        int cores = Math.max(1, Runtime.getRuntime().availableProcessors());
        ActivityManager manager = context.getSystemService(ActivityManager.class);
        if (manager == null) return 1;
        ActivityManager.MemoryInfo memory = new ActivityManager.MemoryInfo();
        manager.getMemoryInfo(memory);
        if (memory.lowMemory) return 1;
        long spare = memory.availMem - memory.threshold;
        int byMemory = (int) Math.max(1, Math.min(Integer.MAX_VALUE, spare / MEMORY_PER_JOB));
        return Math.max(1, Math.min(MAX_JOBS, Math.min(cores, byMemory)));
    }

    // A program that ended by a signal (128 + its number, as Process reports it): the low-memory killer
    // ending a compiler, most likely, with too many running at once.
    private static boolean killed(int code) { return code > 128 && code < 160; }

    private static String hex(byte[] bytes) {
        StringBuilder text = new StringBuilder(bytes.length * 2);
        for (byte b : bytes) text.append(Character.forDigit((b >> 4) & 15, 16)).append(Character.forDigit(b & 15, 16));
        return text.toString();
    }

    // What an object file was made from: its source's bytes, the compile command and the compiler kit.
    // An object whose stamp holds this is up to date and isn't compiled again.
    private static String objectStamp(Context context, Path source, List<String> command) throws IOException {
        try {
            MessageDigest sha = MessageDigest.getInstance("SHA-256");
            sha.update(Files.readAllBytes(source));
            sha.update((String.join("\u0000", command) + "\u0000" + kitId(context)).getBytes(StandardCharsets.UTF_8));
            return hex(sha.digest());
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 is not available.", e);
        }
    }

    private static final class CompileFailure {
        final Path source;
        final int code;
        CompileFailure(Path source, int code) { this.source = source; this.code = code; }
    }

    // One file compiled into objects/chunk-<i>.o, unless its stamp says that object is already this
    // source's (a build the app was closed in the middle of carries on from there). The object is
    // written beside and moved in whole, its stamp after it: a compiler killed half-way leaves no
    // object that looks finished. Null when done, else what failed.
    private static CompileFailure compileOne(Context context, Path objects, Path generated, List<String> base,
                                             int index, Path source) throws IOException, InterruptedException {
        Path object = objects.resolve("chunk-" + index + ".o");
        Path stampFile = objects.resolve("chunk-" + index + ".stamp");
        Path partial = objects.resolve("chunk-" + index + ".o.partial");
        Path programLog = objects.resolve("chunk-" + index + ".log");
        List<String> compile = new ArrayList<>(base);
        compile.addAll(List.of("-c", source.toString(), "-o"));
        String stamp = objectStamp(context, source, compile);
        if (Durable.whole(object, stampFile, stamp)) return null;
        Files.deleteIfExists(stampFile);
        Files.deleteIfExists(partial);
        compile.add(partial.toString());
        Files.deleteIfExists(programLog);
        int code = start(context, objects, "Native compilation", compile, null, programLog.toFile());
        String messages = Files.exists(programLog) ? readText(programLog) : "";
        appendLog(context, "\nNative compilation of " + generated.relativize(source) + (code == 0 ? "" : " failed (" + code + ")") +
                           "\n" + messages);
        Files.deleteIfExists(programLog);
        if (code != 0 || !presentFile(partial)) {
            Files.deleteIfExists(partial);
            return new CompileFailure(source, code != 0 ? code : -1);
        }
        Files.move(partial, object, StandardCopyOption.REPLACE_EXISTING, StandardCopyOption.ATOMIC_MOVE);
        writeText(stampFile, Durable.receipt(stamp, object));  // (one cut short by a phone that went off is compiled again)
        return null;
    }

    // Every source compiled, several at once (compileJobs), into objects, in the sources' order. A
    // compiler killed for memory with others running has its files compiled again one at a time; any
    // other failure names its file.
    private static List<String> compileAll(Context context, Path objects, Path generated, List<Path> sources,
                                           List<String> base, Progress progress)
            throws IOException, InterruptedException {
        Files.createDirectories(objects);
        int jobs = Math.min(compileJobs(context), sources.size());
        appendLog(context, "\nCompiling " + sources.size() + " files, " + jobs + " at a time\n");
        AtomicInteger finished = new AtomicInteger();
        String atOnce = jobs > 1 ? " (" + jobs + " at a time)" : "";
        progress.step("Compiling 0 of " + sources.size() + " files" + atOnce + "…", 0, sources.size());
        List<CompileFailure> failures = Collections.synchronizedList(new ArrayList<>());
        List<Integer> retry = Collections.synchronizedList(new ArrayList<>());
        ExecutorService pool = Executors.newFixedThreadPool(jobs);
        try {
            List<Future<?>> tasks = new ArrayList<>();
            for (int i = 0; i < sources.size(); ++i) {
                final int index = i;
                tasks.add(pool.submit(() -> {
                    if (!failures.isEmpty()) return null;  // another file failed for good: stop early
                    CompileFailure failure = compileOne(context, objects, generated, base, index, sources.get(index));
                    if (failure != null && killed(failure.code) && jobs > 1) retry.add(index);
                    else if (failure != null) failures.add(failure);
                    else {
                        int done = finished.incrementAndGet();
                        progress.step("Compiling " + done + " of " + sources.size() + " files" + atOnce + "…", done, sources.size());
                    }
                    return null;
                }));
            }
            for (Future<?> task : tasks) {
                try {
                    task.get();
                } catch (ExecutionException e) {
                    Throwable cause = e.getCause();
                    if (cause instanceof IOException) throw (IOException) cause;
                    if (cause instanceof InterruptedException) throw (InterruptedException) cause;
                    throw new IOException("Native compilation failed: " + cause, cause);
                }
            }
        } finally {
            // Cancelled or failed: the other compilers are stopped (start() ends each one it waits on).
            pool.shutdownNow();
            while (!pool.awaitTermination(1, java.util.concurrent.TimeUnit.SECONDS)) pool.shutdownNow();
        }
        if (failures.isEmpty() && !retry.isEmpty()) {
            Collections.sort(retry);
            appendLog(context, "\n" + retry.size() + " compilers were stopped for memory: compiling them one at a time\n");
            for (int index : retry) {
                progress.step("Compiling " + (finished.get() + 1) + " of " + sources.size() + " files (low on memory, one at a time)…",
                    finished.get(), sources.size());
                CompileFailure failure = compileOne(context, objects, generated, base, index, sources.get(index));
                if (failure != null) {
                    failures.add(failure);
                    break;
                }
                finished.incrementAndGet();
            }
        }
        if (!failures.isEmpty()) {
            CompileFailure failure = failures.get(0);
            throw new IOException("Native compilation of " + generated.relativize(failure.source) + " failed (" + failure.code +
                                  (killed(failure.code) ? ": stopped by the system, most likely out of memory; close other apps and build again" : "") +
                                  "). See the build log.");
        }
        List<String> objectFiles = new ArrayList<>();
        for (int i = 0; i < sources.size(); ++i) objectFiles.add(objects.resolve("chunk-" + i + ".o").toString());
        return objectFiles;
    }

    // The generated code compiled (into objects, kept across an interrupted build) and linked with the
    // runtime into libmain.so in the stage folder: the same steps for the game and for the self-test.
    private static Path compileAndLink(Context context, Path kit, Path stage, Path generated, Path objects, String game,
                                       Progress progress)
            throws IOException, InterruptedException {
        List<Path> sources;
        try (Stream<Path> entries = Files.walk(generated)) {
            sources = entries.filter(file -> file.toString().endsWith(".cpp")).sorted()
                .collect(Collectors.toList());
        }
        if (sources.size() < 2) throw new IOException("The recompiler did not generate game code.");
        String clang = tool(context, "qilin_clang").getPath();
        Path include = kit.resolve("sysroot/usr/include");
        List<String> base = new ArrayList<>(List.of(clang, "clang", "--target=" + PLATFORM,
            "-std=c++23", "-O2", "-DNDEBUG", "-fPIC", "-ffp-contract=off", "-w", "-nostdinc",
            "-isystem", include.resolve("c++/v1").toString(),
            "-isystem", kit.resolve("clang/include").toString(),
            "-isystem", include.resolve(TRIPLE).toString(), "-isystem", include.toString(),
            "-I", kit.resolve("include").toString(), "-I", generated.toString()));
        base.addAll(DeviceRecipe.compilerFlags());
        List<String> objectFiles = compileAll(context, objects, generated, sources, base, progress);
        stopIfCancelled();
        progress.say("Linking the game runtime…");
        Path abiLib = kit.resolve("sysroot/usr/lib").resolve(TRIPLE);
        Path apiLib = abiLib.resolve("33");
        Path output = stage.resolve("libmain.so");
        List<String> link = new ArrayList<>(List.of(clang, "ld.lld", "-m", X86_64 ? "elf_x86_64" : "aarch64linux",
            "-shared", "--no-undefined", "--eh-frame-hdr"));
        if (!X86_64) link.add("--fix-cortex-a53-843419");
        link.addAll(List.of("-z", "now", "-z", "relro", "-z", "max-page-size=16384", "-soname", "libmain.so",
            "-o", output.toString(), apiLib.resolve("crtbegin_so.o").toString()));
        link.addAll(objectFiles);
        link.addAll(List.of("--whole-archive", kit.resolve("games").resolve(game + ".a").toString(), kit.resolve("runtime.a").toString(),
            "--no-whole-archive", "-L" + apiLib, "-L" + abiLib,
            "-landroid", "-llog", "-lOpenSLES", "--start-group", "-l:libc++_static.a",
            "-l:libc++abi.a", "-l:libunwind.a", kit.resolve("builtins.a").toString(),
            "--end-group", "-ldl", "-lm", "-lc", apiLib.resolve("crtend_so.o").toString()));
        runAgain(context, stage, "Native linker", link, null);
        return output;
    }

    // The toolchain on this device, end to end, on a few instructions of a program that isn't the
    // game: the recompiler, the compiler and the linker, as a build runs them. CI runs it in an
    // emulator (a debug APK, LauncherActivity's qilin.selftest extra); no game data is needed.
    static void selfTest(Context context, Progress progress) throws IOException, InterruptedException {
        Path root = root(context);
        withBuildLock(root, () -> {
            writeText(log(context).toPath(), "Self-test\n");
            unpack(context, root.resolve("kit"));
            try (BuildJob job = new BuildJob(root.resolve("selftest"))) {
                // The compiler on its own first, from this app's process (Android's system call
                // filter applies to it, not to a debugging shell's).
                run(context, job.stage, "Self-test compiler version", List.of(tool(context, "qilin_clang").getPath(), "version"));
                Path generated = Files.createDirectory(job.stage.resolve("generated"));
                DeviceRecipe.selfTest(context, job.stage, generated);
                Path output = compileAndLink(context, root.resolve("kit"), job.stage, generated,
                    job.stage.resolve("objects"), DeviceRecipe.selfTestGame(), progress);
                if (Files.size(output) == 0) throw new IOException("The self-test linked an empty library.");
            }
        });
    }

    private static void buildLocked(Context context, String game, Progress progress)
            throws IOException, InterruptedException {
        Path kit = root(context).resolve("kit");
        Path work = work(context, game);
        Path done = work.resolve("complete");
        String input = inputId(context, game);
        writeText(log(context).toPath(), "Preparing " + DeviceRecipe.title(context, game) + " on this device\n");
        File disc = DeviceRecipe.input(context, game);
        progress.say("Checking your game image…");
        DeviceRecipe.checkDisc(context, game, root(context), disc);
        // The lift's sources, their objects and the library take a few GB at the build's peak: a phone
        // short of that is told so now, not by a compiler's "no space left" half an hour in.
        long free = roomIn(context, root(context).toFile());
        if (free > 0 && free < MIN_FREE_SPACE)
            throw new IOException("Building needs about " + (MIN_FREE_SPACE >> 30) + " GB free on this device; it has " +
                                  String.format(java.util.Locale.ROOT, "%.1f", free / (double) (1L << 30)) +
                                  " GB. Free some space and build again.");
        progress.say("Preparing compiler files…");
        unpack(context, kit);
        try (BuildJob job = new BuildJob(work.resolve("job"))) {
            Path stage = job.stage;
            Path generated = Files.createDirectory(stage.resolve("generated"));
            stopIfCancelled();
            progress.say("Recompiling your game image…");
            DeviceRecipe.generate(context, game, disc, kit, stage, generated);
            // The objects outlive the job folder: a build the app was closed in the middle of
            // compiles only what it hadn't finished (each object's stamp names its source).
            Path objects = work.resolve("objects");
            Path output = compileAndLink(context, kit, stage, generated, objects, game, progress);
            if (!input.equals(inputId(context, game))) throw new IOException("The game image changed during compilation.");
            if (Files.size(output) == 0 || !output.toFile().setReadOnly())
                throw new IOException("Could not make the game runtime read-only.");
            Path receipt = stage.resolve("complete");
            // On the storage before the receipt that vouches for it: a phone that went off just after the
            // build could keep the receipt and a cut library, "Ready" and never starting.
            Durable.force(output);
            writeText(receipt, Durable.receipt(input, output));
            Files.deleteIfExists(done);
            Files.move(output, library(context, game).toPath(), StandardCopyOption.REPLACE_EXISTING,
                StandardCopyOption.ATOMIC_MOVE);
            Files.move(receipt, done, StandardCopyOption.ATOMIC_MOVE);
            try {
                clearTree(objects);  // hundreds of MB, of no use once the library is made
            } catch (IOException e) {
                Log.w("QilinBuild", "Cannot remove the compiled objects", e);
            }
        }
    }
}
