package com.octopath0.mali;
import android.os.Environment;
import java.io.*;
import java.text.SimpleDateFormat;
import java.util.*;
public final class FileLogger {
    private static boolean initialized = false;
    public static File getLogFile() {
        File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
        if (dir != null && !dir.exists()) dir.mkdirs();
        return new File(dir, "octopath0_log.txt");
    }
    public static synchronized void init() {
        if (initialized) return;
        initialized = true;
        final File f = getLogFile();
        writeLine("=== Octopath 0 Mali Log Started ===");
        final Thread.UncaughtExceptionHandler old = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler((t, e) -> {
            writeLine("[FATAL] " + t.getName());
            try (PrintWriter pw = new PrintWriter(new FileWriter(f, true))) { e.printStackTrace(pw); } catch (Exception ignored) {}
            if (old != null) old.uncaughtException(t, e);
        });
        try {
            int pid = android.os.Process.myPid();
            Runtime.getRuntime().exec(new String[]{"logcat", "-v", "time", "--pid=" + pid, "-f", f.getAbsolutePath()});
        } catch (Exception e) { writeLine("[WARN] " + e.getMessage()); }
    }
    public static void writeLine(String msg) {
        try (PrintWriter pw = new PrintWriter(new FileWriter(getLogFile(), true))) {
            String ts = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(new Date());
            pw.println("[" + ts + "] " + msg);
        } catch (Exception ignored) {}
    }
}
