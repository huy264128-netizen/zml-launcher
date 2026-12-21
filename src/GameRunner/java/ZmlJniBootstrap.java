package org.zml.launcher;

import java.io.OutputStream;
import java.io.PrintStream;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;

// 由 C++ DefineClass 装入，不要求用户 classpath 包含启动器文件。
public final class ZmlJniBootstrap extends OutputStream {
    private static native void writeBytes(byte[] bytes, int offset, int length);
    private static native boolean stopRequested();
    private static native boolean exitRequested();

    @Override public void write(int value) {
        byte[] bytes = {(byte) value};
        writeBytes(bytes, 0, 1);
    }

    @Override public void write(byte[] bytes, int offset, int length) {
        writeBytes(bytes, offset, length);
    }

    public static int run(String mainClass, String[] arguments) throws Exception {
        PrintStream log = new PrintStream(new ZmlJniBootstrap(), true, "UTF-8");
        System.setOut(log);
        System.setErr(log);
        if (stopRequested())
            return -1;

        ThreadGroup group = new ThreadGroup("ZML game");
        Throwable[] failure = new Throwable[1];
        ClassLoader loader = ClassLoader.getSystemClassLoader();
        Thread main = new Thread(group, () -> {
            try {
                Class<?> type = Class.forName(mainClass, true, loader);
                Method method = type.getMethod("main", String[].class);
                if (!Modifier.isStatic(method.getModifiers()) || method.getReturnType() != void.class)
                    throw new NoSuchMethodException("Expected public static void main(String[])");
                method.invoke(null, (Object) arguments);
            } catch (InvocationTargetException error) {
                failure[0] = error.getCause();
            } catch (Throwable error) {
                failure[0] = error;
            }
        }, "ZML game main");
        main.setContextClassLoader(loader);
        // 不属于游戏线程组，因此不会中断自己或启动器的 JNI 调用线程。
        Thread stopMonitor = new Thread(() -> {
            try {
                while (!stopRequested())
                    Thread.sleep(50);
                group.interrupt();
            } catch (InterruptedException ignored) {
                Thread.currentThread().interrupt();
            } catch (Throwable error) {
                error.printStackTrace(System.err);
            }
        }, "ZML game stop monitor");
        stopMonitor.setDaemon(true);
        main.start();
        stopMonitor.start();
        main.join();
        if (failure[0] != null && !exitRequested()) {
            failure[0].printStackTrace(System.err);
            return -1;
        }
        // 原始退出码保存在 native 状态，由 C++ 在 DestroyJavaVM 后发送。
        return exitRequested() ? 0 : stopRequested() ? -1 : 0;
    }
}
