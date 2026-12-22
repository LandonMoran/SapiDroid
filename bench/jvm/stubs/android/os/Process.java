package android.os;
public final class Process {
    public static int myPid(){ return 1; }
    public static void killProcess(int pid){ throw new RuntimeException("killProcess " + pid); }
}
