package com.octopath0.mali;
import android.content.Context;
import android.os.Environment;
import java.io.*;
import java.text.SimpleDateFormat;
import java.util.*;
public final class FileLogger {
    private static File appLogFile;
    public static void init() {}
    public static synchronized void init(Context ctx) {
        if (appLogFile != null || ctx == null) return;
        appLogFile = new File(ctx.getExternalFilesDir(null), "octopath0_log.txt");
        writeLine("=== Octopath 0 Mali Log Started ===");
        final Thread.UncaughtExceptionHandler old = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
            writeLine("[FATAL] " + t.getName() + ": " + e);
            try (PrintWriter pw = new PrintWriter(new FileWriter(appLogFile, true))) { e.printStackTrace(pw); } catch (Exception ignored) {}
            if (old != null) old.uncaughtException(t, e);
        });
    }
    public static void writeLine(String msg) {
        String ts = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(new Date());
        String line = "[" + ts + "] " + msg;
        if (appLogFile != null) try (PrintWriter pw = new PrintWriter(new FileWriter(appLogFile, true))) { pw.println(line); } catch (Exception ignored) {}
        try { File pub = new File(Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS), "octopath0_log.txt"); try (PrintWriter pw = new PrintWriter(new FileWriter(pub, true))) { pw.println(line); } } catch (Exception ignored) {}
    }
}
