public final class RunnerFixture {
    public static void main(String[] args) throws Exception {
        switch (args[0]) {
            case "pipes":
                new java.io.FileOutputStream(java.io.FileDescriptor.out)
                        .write("native-ZML1abcd".getBytes("UTF-8"));
                System.out.print(args[1]);
                return;
            case "normal":
                System.out.println("cwd=" + System.getProperty("user.dir"));
                System.out.println("contextLoader=" + (Thread.currentThread().getContextClassLoader()
                        == RunnerFixture.class.getClassLoader()));
                for (int i = 1; i < args.length; ++i)
                    System.out.println("arg[" + args[i] + "]");
                System.err.println("stderr-marker");
                return;
            case "exception":
                throw new IllegalStateException("fixture failure 中文");
            case "ignore-stop":
                System.out.println("WAITING_FOR_KILL");
                for (;;) {
                    try {
                        Thread.sleep(60000);
                    } catch (InterruptedException ignored) {
                        System.out.println("IGNORED_STOP");
                    }
                }
            case "wait":
            case "wait-hold":
            case "background-wait":
                Thread child = new Thread(() -> {
                    System.out.println("CHILD_READY");
                    try {
                        Thread.sleep(60000);
                    } catch (InterruptedException expected) {
                        System.out.println("CHILD_INTERRUPTED");
                    }
                });
                child.start();
                System.out.println("MAIN_READY");
                if (args[0].equals("background-wait"))
                    return;
                try {
                    Thread.sleep(60000);
                } catch (InterruptedException expected) {
                    System.out.println("MAIN_INTERRUPTED");
                    if (args[0].equals("wait-hold"))
                        Thread.sleep(500); // 验证 Runner 析构后 native 目录仍由工作线程持有。
                }
                return;
            case "background":
                new Thread(() -> {
                    try {
                        Thread.sleep(300);
                        System.out.println("BACKGROUND_DONE");
                    } catch (InterruptedException expected) {
                        Thread.currentThread().interrupt();
                    }
                }).start();
                System.out.println("MAIN_RETURNED");
                return;
            case "exit":
                Runtime.getRuntime().addShutdownHook(new Thread(() -> System.out.println("SHUTDOWN_HOOK")));
                System.out.println("EXITING_PROCESS");
                try {
                    System.exit(args.length > 1 ? Integer.parseInt(args[1]) : 23);
                } finally {
                    System.out.println("EXIT_FINALLY");
                }
                System.out.println("UNEXPECTED_AFTER_EXIT");
                return;
            case "halt":
                Runtime.getRuntime().addShutdownHook(new Thread(() -> System.out.println("SHUTDOWN_HOOK")));
                Runtime.getRuntime().halt(31);
                System.out.println("UNEXPECTED_AFTER_EXIT");
                return;
            case "runtime-exit":
                Runtime.getRuntime().exit(29);
                System.out.println("UNEXPECTED_AFTER_EXIT");
                return;
            case "background-exit":
                new Thread(() -> System.exit(42)).start();
                return;
            case "exit-with-workers":
                java.util.concurrent.CountDownLatch ready = new java.util.concurrent.CountDownLatch(1);
                new Thread(() -> {
                    ready.countDown();
                    try {
                        Thread.sleep(60000);
                    } catch (InterruptedException expected) {
                        System.out.println("EXIT_WORKER_INTERRUPTED");
                    }
                }).start();
                ready.await();
                System.exit(35);
                return;
            case "two-exits":
                try {
                    System.exit(13);
                } catch (ThreadDeath expected) {
                    System.out.println("CAUGHT_FIRST_EXIT");
                }
                System.exit(14);
                return;
            default:
                throw new IllegalArgumentException(args[0]);
        }
    }
}
