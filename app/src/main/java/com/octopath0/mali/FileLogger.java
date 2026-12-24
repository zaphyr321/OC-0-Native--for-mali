package com.octopath0.mali;

import android.os.Environment;
import java.io.File;
import java.io.FileWriter;
import java.io.PrintWriter;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

public final class FileLogger {
    private static boolean initialized = false;

    public static File getLogFile() {
        File dir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
        if (dir != null && !dir.exists()) {
            dir.mkdirs();
        }
        return new File(dir, "octopath0_log.txt");
    }

    public static synchronized void init() {
        if (initialized) return;
        initialized = true;

        final File logFile = getLogFile();
        writeLine("=== Octopath Traveler 0 Mali Port Log Started ===");

        final Thread.UncaughtExceptionHandler defaultHandler = Thread.getDefaultUncaughtExceptionHandler();
        Thread.setDefaultUncaughtExceptionHandler(new Thread.UncaughtExceptionHandler() {
            @Override
            public void uncaughtException(Thread thread, Throwable throwable) {
                writeLine("[FATAL CRASH] Thread: " + thread.getName());
                try (PrintWriter pw = new PrintWriter(new FileWriter(logFile, true))) {
                    throwable.printStackTrace(pw);
                    pw.flush();
                } catch (Exception ignored) {}
                if (defaultHandler != null) {
                    defaultHandler.uncaughtException(thread, throwable);
                }
            }
        });

        try {
            int pid = android.os.Process.myPid();
            Runtime.getRuntime().exec(new String[]{
                "logcat", "-v", "time", "--pid=" + pid, "-f", logFile.getAbsolutePath()
            });
        } catch (Exception e) {
            writeLine("[WARN] Logcat gagal dimulai: " + e.getMessage());
        }
    }

    public static void writeLine(String msg) {
        try (PrintWriter pw = new PrintWriter(new FileWriter(getLogFile(), true))) {
            String time = new SimpleDateFormat("HH:mm:ss.SSS", Locale.US).format(new Date());
            pw.println("[" + time + "] " + msg);
            pw.flush();
        } catch (Exception ignored) {}
    }
}
