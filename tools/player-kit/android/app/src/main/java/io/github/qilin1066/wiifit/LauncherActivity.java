package io.github.qilin1066.wiifit;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Context;
import android.content.Intent;
import android.content.pm.FeatureInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Bundle;
import android.provider.DocumentsContract;
import android.util.Log;
import android.widget.Button;
import android.widget.CheckBox;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.List;

// The app's first screen: the games' extracted discs copied in from the
// phone's storage (the folders the player extracted with Dolphin on their PC),
// each game's Build or Play, the touch controls' switch, help, and the last
// run's log. The on-device app is one for all the games: each disc copied in
// is told which game it is (DeviceRecipe.gameOf) and kept as that game's, with
// its own build and saves, beside the other games'.
public final class LauncherActivity extends Activity {
    private static final int IMPORT = 1, EXPORT_LOG = 2, IMPORT_IMAGE = 3, EXPORT_SAVES = 4, IMPORT_SAVES = 5;
    private Button choose, log, imageButton, saves, restore;
    // Each game's Build or Play button (DeviceRecipe.games), shown once its disc is copied in.
    private final List<Button> games = new ArrayList<>();
    private boolean copying;
    private TextView status;
    private static File discs(Context c) {
        File dir = c.getExternalFilesDir(null);
        return dir != null ? dir : c.getFilesDir();
    }
    // A game's copied disc: <the app's external files>/<game>/disc, holding sys and files
    // (or the DATA folder Dolphin's "Extract Entire Disc" makes, inside it).
    private static File discRoot(Context c, String game) {
        return DeviceBuild.importedImage(c, game, importDestination(c, game));
    }
    private static File importDestination(Context c, String game) { return new File(discs(c), game + "/disc"); }
    // A chosen disc's copy, until it is told which game it is (DeviceBuild.importDisc).
    private static File incoming(Context c) { return new File(discs(c), "disc.incoming"); }
    static File gameFolder(Context c, String game) {
        File data = new File(discRoot(c, game), "DATA");
        return complete(data) ? data : discRoot(c, game);
    }
    private static boolean complete(File folder) {
        return new File(folder, "sys/main.dol").isFile() && new File(folder, "sys/boot.bin").isFile()
            && new File(folder, "sys/fst.bin").isFile() && new File(folder, "files").isDirectory();
    }
    private boolean hasVulkan13() {
        for (FeatureInfo f : getPackageManager().getSystemAvailableFeatures())
            if (PackageManager.FEATURE_VULKAN_HARDWARE_VERSION.equals(f.name) && f.version >= 0x00403000) return true;
        return false;
    }
    private String title() { return getString(R.string.app_name); }
    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        LinearLayout view = new LinearLayout(this);
        view.setOrientation(LinearLayout.VERTICAL);
        int pad = Math.round(20 * getResources().getDisplayMetrics().density);
        view.setPadding(pad, pad, pad, pad);
        TextView name = new TextView(this);
        name.setText(title()); name.setTextSize(28);
        name.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(name);
        TextView notice = new TextView(this);
        notice.setText("Experimental Android build\nAndroid 13+ · ARM64 · Vulkan 1.3");
        notice.setTextSize(14); notice.setPadding(0, 8, 0, pad); view.addView(notice);
        status = new TextView(this); status.setTextSize(18);
        status.setTypeface(null, android.graphics.Typeface.BOLD); view.addView(status);
        TextView instruction = new TextView(this);
        instruction.setText(DeviceBuild.installed(this)
            ? "Choose your own extracted disc folder: " + DeviceRecipe.names() + ". The app tells which game it is "
              + "and copies it in; then build that game on this device. With several discs, add each: every game keeps "
              + "its own copy, build and saves."
            : "Choose the folder of your extracted disc: the same one you built this app from on your PC, "
              + "the folder holding sys and files. It is copied onto this phone, so allow space for a full copy.");
        instruction.setPadding(0, 8, 0, 12); view.addView(instruction);
        choose = new Button(this); choose.setAllCaps(false); view.addView(choose);
        choose.setOnClickListener(v -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE), IMPORT));
        // A disc image read on the phone itself (an .rvz or .wia, which keep the game's partition as it is: the
        // recompiler unpacks it), with no PC and no Dolphin. Only where the app builds the game itself.
        if (DeviceBuild.installed(this)) {
            Button image = new Button(this); image.setAllCaps(false); image.setText("Choose a disc image (.rvz or .wia)");
            view.addView(image); imageButton = image;
            image.setOnClickListener(v -> {
                Intent pick = new Intent(Intent.ACTION_OPEN_DOCUMENT);
                pick.addCategory(Intent.CATEGORY_OPENABLE);
                pick.setType("*/*");
                startActivityForResult(pick, IMPORT_IMAGE);
            });
        }
        for (String game : DeviceRecipe.games(this)) {
            Button play = new Button(this); play.setAllCaps(false); view.addView(play); games.add(play);
            play.setOnClickListener(v -> {
                if (DeviceBuild.ready(this, game)) startGame(game);
                else buildGame(game);
            });
        }
        android.content.SharedPreferences preferences = getSharedPreferences("controls", MODE_PRIVATE);
        CheckBox touch = new CheckBox(this); touch.setText("Use touch controls");
        touch.setChecked(preferences.getBoolean("touch", true)); view.addView(touch);
        touch.setOnCheckedChangeListener((button, checked) -> preferences.edit().putBoolean("touch", checked).apply());
        Button help = new Button(this); help.setText("Controls & setup help"); help.setAllCaps(false); view.addView(help);
        help.setOnClickListener(v -> message("Playing " + title(),
            "Game folder: extract your own disc (USA: Wii Fit revision 1 or Wii Fit Plus revision 0) with Dolphin on your PC (right-click the game, Properties, "
            + "Filesystem, right-click the disc, Extract Entire Disc), copy that folder to this phone and choose it here.\n\n"
            + "Touch controls: a touch on the picture points the Wii Remote there and presses A (Tap: aim points only, for "
            + "aiming while you press B or another button). A, B, 1, 2, −, Home and + are the remote's buttons. The stick is "
            + "the Nunchuk's when the game has one plugged in (with C, Z and its thrust), and the remote's cross pad otherwise.\n\n"
            + "Motion: drag on Swing the way to swing and let go to strike, as the desktop's swing keys do. Hold Tilt to "
            + "twist (left, right) or tilt (up, down). Thrust, Flick, Shake, Sideways (held like a NES pad) and "
            + "Recentre are the desktop's motion keys.\n\n"
            + "Balance Board: the board is simulated, as on the desktop without a real one. Drag on Lean to move your centre of "
            + "balance (up is forward); it goes back to the middle when you let go. Hold Step off to step off the board, "
            + "Push to press down on it (as landing from a jump), and Board is its own button. Your weight is the one in "
            + "Settings (Controls). The board can't feel you: steady poses, steps and runs are what you make with the Lean pad "
            + "and Step off, so exercises that want your whole body's movement are played with a finger.\n\n"
            + "Tap Settings in-game for the touch-operated settings menu. Switch off touch controls to play with a controller; "
            + "Settings stays available either way.\n\n"
            + "The game's reset, and restoring a save, close the game and bring you back here: tap Play again to restart. "
            + "Device testing is still needed."));
        log = new Button(this); log.setText("Save troubleshooting log"); log.setAllCaps(false); view.addView(log);
        log.setOnClickListener(v -> {
            if (!logFile().isFile()) { message("No log yet", "Build or start the game first."); return; }
            startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("text/plain")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE, logFile().getName()), EXPORT_LOG);
        });
        // The games' saves, Miis and settings as one zip kept where the player chooses: uninstalling the app or
        // changing phones deleted them all.
        saves = new Button(this); saves.setText("Export saves"); saves.setAllCaps(false); view.addView(saves);
        saves.setOnClickListener(v -> {
            if (!dataFolder().isDirectory()) { message("No saves yet", "Play a game first."); return; }
            startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("application/zip")
                .addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE, "wiifit-saves.zip"), EXPORT_SAVES);
        });
        restore = new Button(this); restore.setText("Import saves"); restore.setAllCaps(false); view.addView(restore);
        restore.setOnClickListener(v -> new AlertDialog.Builder(this).setTitle("Import saves")
            .setMessage("Replace this phone's saves with those in a saves zip exported by this app? Saves the zip doesn't hold are kept. A game still open is closed.")
            .setPositiveButton("Choose the zip", (d, w) -> startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT)
                .setType("application/zip").addCategory(Intent.CATEGORY_OPENABLE), IMPORT_SAVES))
            .setNegativeButton("Cancel", null).show());
        android.widget.ScrollView scroll = new android.widget.ScrollView(this);
        scroll.addView(view); setContentView(scroll);
        // CI's check of the toolchain in an emulator (a debug APK only): see DeviceBuild.selfTest.
        // Once per launch: not again when the activity is recreated (a rotation, say).
        boolean selfTest = BuildConfig.DEBUG && state == null && getIntent().getBooleanExtra("qilin.selftest", false);
        // An earlier version of this app held one disc copy: it becomes its game's. Off the UI thread: an
        // interrupted earlier build's files (hundreds of MB) are deleted with it, and Android ends an app
        // whose screen doesn't answer for five seconds.
        copying = true;
        update();
        status.setText("Getting ready…");
        boolean fresh = state == null;
        new Thread(() -> {
            try {
                DeviceBuild.adoptSingleGameInstall(this, new File(discs(this), "disc"), game -> importDestination(this, game));
            } catch (RuntimeException e) {
                android.util.Log.w("QilinImport", "Cannot take over the earlier app's game copy", e);
            }
            if (fresh) DeviceBuild.clearInterruptedImports(this, incoming(this), "disc.importing", game -> importDestination(this, game),
                new File(discs(this), "disc"));
            // (An image import the app was closed in the middle of: its copy, gigabytes, goes too.)
            if (fresh && new File(discs(this), "disc.image").delete()) Log.i("QilinImport", "Removed an interrupted image copy");
            runOnUiThread(() -> {
                copying = false;
                update();
                if (selfTest) selfTest();
            });
        }, "earlier-install").start();
    }
    // What went wrong, in words: an exception's own message (some have none, and an empty box said
    // nothing), a full phone said as such rather than as "ENOSPC".
    static String reason(Throwable e) {
        String text = e.getMessage();
        if (text == null || text.isEmpty()) text = e.toString();
        if (text.contains("ENOSPC") || text.contains("No space left"))
            return "This phone is out of free space. Free some (a whole extracted disc needs room for its copy, and a build "
                + "needs several GB more), then try again.";
        return text;
    }
    private void selfTest() {
        copying = true; update();
        new Thread(() -> {
            String result;
            try {
                DeviceBuild.selfTest(this, value -> runOnUiThread(() -> status.setText(value)));
                result = "SELFTEST OK\n";
            } catch (Exception e) {
                result = "SELFTEST FAILED: " + e + "\n";
            }
            try {
                java.nio.file.Files.write(DeviceBuild.log(this).toPath(), result.getBytes(java.nio.charset.StandardCharsets.UTF_8),
                    java.nio.file.StandardOpenOption.CREATE, java.nio.file.StandardOpenOption.APPEND);
            } catch (IOException ignored) {}
            String shown = result.trim();
            runOnUiThread(() -> { copying = false; update(); status.setText(shown); });
        }, "self-test").start();
    }
    // The newest of the build log and the games' own logs: the one the last "See the build log", or
    // the game last played, meant.
    private File logFile() {
        File newest = DeviceBuild.log(this);
        for (String game : DeviceRecipe.games(this)) {
            File log = new File(getFilesDir(), "qilin/" + game + "/" + game + ".log");
            if (log.isFile() && (!newest.isFile() || log.lastModified() > newest.lastModified())) newest = log;
        }
        return newest;
    }
    // Every game's saves, Miis and settings (host/src/paths.cpp).
    private File dataFolder() { return new File(getFilesDir(), "qilin"); }
    private void update() {
        choose.setEnabled(!copying); log.setEnabled(!copying); saves.setEnabled(!copying); restore.setEnabled(!copying);
        if (imageButton != null) imageButton.setEnabled(!copying);
        if (copying) { for (Button play : games) play.setEnabled(false); return; }
        boolean supported = hasVulkan13();
        int imported = 0, ready = 0;
        for (int i = 0; i < games.size(); ++i) {
            String game = DeviceRecipe.games(this).get(i);
            boolean has = complete(gameFolder(this, game));
            boolean built = has && DeviceBuild.ready(this, game);
            if (has) ++imported;
            if (built) ++ready;
            Button play = games.get(i);
            play.setVisibility(has ? android.view.View.VISIBLE : android.view.View.GONE);
            play.setText((DeviceBuild.installed(this) && !built ? "Build " : "Play ") + DeviceRecipe.title(this, game));
            play.setEnabled(supported && has);
        }
        status.setText(!supported ? "This device needs a Vulkan 1.3 driver to play."
            : imported == 0 ? "Choose your game's folder to get started" : ready == imported ? "Ready to play" : "Ready to build your game");
        choose.setText(imported == 0 ? "Choose game folder" : DeviceBuild.installed(this) ? "Add or change a game folder" : "Change game folder");
    }
    // The screen stays on while a game builds (tens of minutes on a phone): with it off, the system
    // slows a screen-off app to a crawl or ends it, and the build stopped part-way. (Its compiled files
    // are kept, so a build started again carries on: DeviceBuild.compileAll.)
    private void keepScreenOn(boolean on) {
        if (on) getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        else getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }
    private void buildGame(String game) {
        copying = true;
        update();
        keepScreenOn(true);
        new Thread(() -> {
            try {
                DeviceBuild.build(this, game, value -> runOnUiThread(() -> status.setText(value)));
                runOnUiThread(() -> { keepScreenOn(false); copying = false; update(); });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    keepScreenOn(false);
                    copying = false;
                    update();
                    message("Could not build the game", reason(e));
                });
            }
        }, "device-build").start();
    }
    // The game in a new :game process: the last game's, should it still be ending, ends first
    // (DeviceBuild.endGameProcess), so that no process ever holds two games' libraries.
    private void startGame(String game) {
        copying = true;
        update();
        status.setText("Starting " + DeviceRecipe.title(this, game) + "…");
        new Thread(() -> {
            boolean ended;
            try {
                ended = DeviceBuild.endGameProcess(this);
            } catch (InterruptedException e) {
                ended = false;
            }
            boolean start = ended;
            runOnUiThread(() -> {
                copying = false;
                update();
                // The touch switch goes with the game: the game's process never reads this one's settings.
                if (start) startActivity(new Intent(this, GameActivity.class).putExtra(GameActivity.GAME, game)
                    .putExtra(GameActivity.TOUCH, getSharedPreferences("controls", MODE_PRIVATE).getBoolean("touch", true)));
                else message("Could not start the game", "The last game is still closing. Try again in a moment.");
            });
        }, "game-start").start();
    }
    private void message(String title, String text) {
        new AlertDialog.Builder(this).setTitle(title).setMessage(text).setPositiveButton("OK", null).show();
    }
    private long copyTree(Uri tree, String id, File into, long copied, java.util.Set<String> skip) throws IOException {
        return DocumentTree.copy(getContentResolver(), tree, id, into, copied, true, 64L << 20,
            total -> runOnUiThread(() -> status.setText("Preparing your game… " + (total >> 20) + " MB copied")), skip);
    }
    // The chosen image copied onto the phone (the recompiler runs as its own process, which can't read
    // the picker's document), checked to be one of this app's games in seconds, and unpacked into
    // `temporary` by the recompiler (qilin extract); the copy is removed after. An encrypted image (an
    // .iso, .wbfs or .ciso of a retail disc) is said so: those need converting to .rvz on a PC first.
    private File unpackImage(Uri uri, File temporary) throws IOException, InterruptedException {
        File image = new File(discs(this), "disc.image");
        long size = -1;
        try (android.database.Cursor c = getContentResolver().query(uri, new String[] { android.provider.OpenableColumns.SIZE }, null, null, null)) {
            if (c != null && c.moveToFirst() && !c.isNull(0)) size = c.getLong(0);
        }
        long free = discs(this).getUsableSpace();
        if (size > 0 && 2 * size + (1L << 30) > free)
            throw new IOException(String.format(java.util.Locale.ROOT,
                "The image and its unpacked disc need about %.1f GB free on this device and %.1f GB are free. Free some space, then try again.",
                (2 * size + (1L << 30)) / 1e9, free / 1e9));
        try {
            long copied = 0;
            try (InputStream in = getContentResolver().openInputStream(uri);
                 OutputStream out = new java.io.FileOutputStream(image)) {
                if (in == null) throw new IOException("Cannot open the disc image.");
                byte[] buffer = new byte[1 << 20];
                for (int n; (n = in.read(buffer)) != -1;) {
                    out.write(buffer, 0, n);
                    long before = copied >> 28;
                    copied += n;
                    if (copied >> 28 != before) {
                        final long done = copied;
                        runOnUiThread(() -> status.setText(String.format(java.util.Locale.ROOT, "Copying the disc image… %.1f GB", done / 1e9)));
                    }
                }
            }
            if (size > 0 && copied != size) throw new IOException("The disc image was cut short while copying: choose it again.");
            runOnUiThread(() -> status.setText("Checking which game it is…"));
            DeviceBuild.identifyEarly(this, image);
            runOnUiThread(() -> status.setText("Unpacking the disc image…"));
            // The unpacker's own words kept apart from the log, so that the player is told why it stopped:
            // every exit 4 was called an encrypted image, and a newer RVZ version or a Japanese disc's
            // names (which it also can't unpack here) were explained wrongly.
            File said = new File(discs(this), "disc-unpack.txt");
            int code;
            String message = "";
            try {
                code = DeviceBuild.start(this, discs(this).toPath(), "Disc unpack",
                    java.util.List.of(DeviceBuild.tool(this, "qilin_lift").getPath(), "extract", image.getPath(), "--out", temporary.getPath()),
                    null, said);
                if (said.isFile()) {
                    message = new String(java.nio.file.Files.readAllBytes(said.toPath()), java.nio.charset.StandardCharsets.UTF_8).trim();
                    DeviceBuild.appendLog(this, "\nDisc unpack\n" + message + "\n");
                }
            } finally {
                if (said.exists() && !said.delete()) Log.w("QilinImport", "Cannot remove the unpacker's message");
            }
            int lastLine = message.lastIndexOf('\n');
            String reason = lastLine >= 0 ? message.substring(lastLine + 1) : message;
            if (code == 4 && reason.contains("encrypted"))
                throw new IOException("This disc image keeps the game encrypted (an .iso, .wbfs or .ciso of a retail disc), which this phone "
                    + "can't read. Convert it to .rvz in Dolphin on a PC (right-click the game, Convert File, RVZ) and choose that.");
            if (code == 4)
                throw new IOException((reason.isEmpty() ? "This disc image can't be unpacked on the phone." : reason)
                    + " On a PC, extract the disc with Dolphin (or convert it to .rvz) and choose that instead.");
            if (code != 0)
                throw new IOException(reason.isEmpty() ? "The disc image couldn't be unpacked (" + code + "). See the build log." : reason);
            return temporary;
        } finally {
            if (image.exists() && !image.delete()) Log.w("QilinImport", "Cannot remove the copied disc image");
        }
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null) return;
        if (copying) return;
        Uri uri = data.getData();
        copying = true; update();
        status.setText(request == IMPORT || request == IMPORT_IMAGE ? "Copying the game…" : request == EXPORT_SAVES ? "Exporting saves…"
            : request == IMPORT_SAVES ? "Importing saves…" : "Exporting log…");
        new Thread(() -> {
            try {
                if (request == IMPORT_IMAGE) {
                    String added = DeviceBuild.importDisc(this, incoming(this), game -> importDestination(this, game), "disc.importing",
                                                          temporary -> unpackImage(uri, temporary));
                    if (added != null) {
                        String name = DeviceRecipe.title(this, added);
                        runOnUiThread(() -> { copying = false; update(); status.setText(name + " is added. Tap Build " + name + " to build it."); });
                        return;
                    }
                } else if (request == IMPORT) {
                    String added = DeviceBuild.importDisc(this, incoming(this), game -> importDestination(this, game), "disc.importing", temporary -> {
                        // The disc's sys folder first, and which game it is, then its files (the gigabytes).
                        String top = DocumentsContract.getTreeDocumentId(uri);
                        DocumentTree.Entry files = DocumentTree.folder(getContentResolver(), uri, top, "files");
                        DocumentTree.Entry dataFolder = DocumentTree.folder(getContentResolver(), uri, top, "DATA");
                        DocumentTree.Entry dataFiles = dataFolder == null ? null : DocumentTree.folder(getContentResolver(), uri, dataFolder.id, "files");
                        java.util.Set<String> later = new java.util.HashSet<>();
                        if (files != null) later.add(files.id);
                        if (dataFiles != null) later.add(dataFiles.id);
                        long copied = copyTree(uri, top, temporary, 0, later);
                        File discFolder = new File(temporary, "sys").isDirectory() || dataFolder == null ? temporary : new File(temporary, "DATA");
                        DocumentTree.Entry discFiles = discFolder == temporary ? files : dataFiles;
                        if (discFiles != null && new File(discFolder, "sys").isDirectory()) {
                            File filesFolder = new File(discFolder, "files");
                            if (DeviceBuild.installed(this)) {
                                runOnUiThread(() -> status.setText("Checking which game it is…"));
                                if (!filesFolder.mkdir()) throw new IOException("Cannot prepare the game's copy.");
                                DeviceBuild.identifyEarly(this, discFolder);
                                if (!filesFolder.delete()) throw new IOException("Cannot prepare the game's copy.");
                            }
                            // Room for it, said before the copy rather than as "no space" gigabytes into it
                            // (with 1 GB to spare: the build needs its own room after, which it checks).
                            long needed = DocumentTree.size(getContentResolver(), uri, discFiles.id), free = temporary.getUsableSpace();
                            if (needed + (1L << 30) > free)
                                throw new IOException(String.format(java.util.Locale.ROOT,
                                    "The disc's files need %.1f GB free on this device and %.1f GB are free. Free some space, then add the disc again.",
                                    (needed + (1L << 30)) / 1e9, free / 1e9));
                            copied = copyTree(uri, discFiles.id, filesFolder, copied, java.util.Set.of());
                        }
                        // (Another layout's files folder, not the disc's: copied too, as before.)
                        if (files != null && discFiles != files) copyTree(uri, files.id, new File(temporary, "files"), copied, java.util.Set.of());
                        File inside = new File(temporary, "DATA");
                        if (!complete(temporary) && !complete(inside))
                            throw new IOException("This folder isn't a whole extracted disc: it needs sys/main.dol, sys/boot.bin, "
                                + "sys/fst.bin and files (or the DATA folder holding them). Extract the entire disc with Dolphin.");
                        if (DeviceBuild.installed(this)) runOnUiThread(() -> status.setText("Checking which game it is…"));
                        return complete(inside) ? inside : temporary;
                    });
                    // Said which game the disc is (the app tells, as the README says), and what's next.
                    if (added != null) {
                        String name = DeviceRecipe.title(this, added);
                        String next = DeviceBuild.installed(this) ? " Tap Build " + name + " to build it." : "";
                        runOnUiThread(() -> { copying = false; update(); status.setText(name + " is added." + next); });
                        return;
                    }
                } else if (request == EXPORT_SAVES || request == IMPORT_SAVES) {
                    // (A game still running keeps its save in memory and would write it over the one put back.
                    // An export leaves it be: each file is written whole beside the old one and put in its place.)
                    if (request == IMPORT_SAVES && !DeviceBuild.endGameProcess(this)) throw new IOException("The game is still closing. Try again in a moment.");
                    if (request == EXPORT_SAVES) {
                        try (OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {
                            if (out == null) throw new IOException("Cannot write the saves.");
                            SaveArchive.write(dataFolder(), out);
                        }
                    } else {
                        int restored;
                        try (InputStream in = getContentResolver().openInputStream(uri)) {
                            if (in == null) throw new IOException("Cannot read the saves.");
                            restored = SaveArchive.restore(in, dataFolder().toPath().getParent());
                        }
                        runOnUiThread(() -> { copying = false; update(); message("Saves imported", restored + " files were put back. The game uses them when it next starts."); });
                        return;
                    }
                } else if (request == EXPORT_LOG) {
                    try (InputStream in = new FileInputStream(logFile());
                         OutputStream out = getContentResolver().openOutputStream(uri, "wt")) {  // (truncated: "w" left a longer old file's tail on some providers)
                        if (out == null) throw new IOException("Cannot write the log.");
                        byte[] buffer = new byte[65536]; int n;
                        while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
                    }
                }
                runOnUiThread(() -> { copying = false; update(); });
            } catch (Exception e) {
                String title = request == IMPORT ? "Could not use this folder" : request == IMPORT_IMAGE ? "Could not use this disc image"
                    : request == EXPORT_SAVES ? "Could not export the saves" : request == IMPORT_SAVES ? "Could not import the saves" : "Could not save the log";
                runOnUiThread(() -> { copying = false; update(); message(title, reason(e)); });
            }
        }, "disc-copy").start();
    }
}
