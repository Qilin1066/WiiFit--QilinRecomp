package io.github.qilin1066.wiifit;

import android.content.Context;
import java.io.File;
import java.io.IOException;
import java.nio.file.Path;
import java.util.List;

final class DeviceRecipe {
    private DeviceRecipe() {}

    private static final class Build {
        final String title, product, files;
        Build(String title, String product, String files) {
            this.title = title;
            this.product = product;
            this.files = files;
        }
    }

    private static Build chosen(Context context) {
        switch (context.getString(R.string.qilin_game)) {
            case "wiifit": return new Build("Wii Fit (USA)", "RFNE01", "48");
            case "wiifitplus": return new Build("Wii Fit Plus (USA)", "RFPE01", "64");
            default: throw new IllegalStateException("No on-device recipe for this game.");
        }
    }

    static File input(Context context) { return LauncherActivity.gameFolder(context); }
    static File identityFile(Context context) { return new File(input(context), "sys/main.dol"); }
    static List<String> compilerFlags() { return List.of(); }

    static void checkDisc(Context context, Path work, File disc) throws IOException, InterruptedException {
        DeviceBuild.run(context, work, "Disc check", List.of(DeviceBuild.tool(context, "qilin_lift").getPath(),
            "identify", disc.getPath(), "--json", "--build", chosen(context).title));
    }

    static void generate(Context context, File disc, Path kit, Path stage, Path output)
            throws IOException, InterruptedException {
        Build build = chosen(context);
        DeviceBuild.run(context, stage, "Game recompiler", List.of(DeviceBuild.tool(context, "qilin_lift").getPath(),
            "lift", new File(disc, "sys/main.dol").getPath(), "-o", output.toString(), "--plan",
            kit.resolve("plans").resolve(build.product + ".tsv").toString(), "--files", build.files));
    }
}
