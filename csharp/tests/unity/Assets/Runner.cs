using System;
using System.IO;
using System.Text;
using System.Threading;
using UnityEngine;

// Runs all C# tests and then the benchmark when the program starts, on a
// thread of its own, and shows their output on the screen and in the log.
public sealed class Runner : MonoBehaviour {
    sealed class Lines : TextWriter {
        readonly StringBuilder text = new StringBuilder();
        public override Encoding Encoding => Encoding.UTF8;
        public override void Write(char value) {
            lock (text) text.Append(value);
        }
        public override void WriteLine(string line) {
            lock (text) text.Append(line).Append('\n');
            Debug.Log("XBUFFER " + line);
        }
        public override string ToString() {
            lock (text) return text.ToString();
        }
    }
    readonly Lines lines = new Lines();
    Vector2 scroll;

    [RuntimeInitializeOnLoadMethod]
    static void Create() => new GameObject("Runner").AddComponent<Runner>();

    void Start() {
        Screen.sleepTimeout = SleepTimeout.NeverSleep;
        string corpora = Path.Combine(Application.temporaryCachePath, "corpus");
        if (Directory.Exists(corpora)) Directory.Delete(corpora, true);
        Directory.CreateDirectory(corpora);
        foreach (var file in Resources.LoadAll<TextAsset>("corpus"))
            File.WriteAllBytes(Path.Combine(corpora, file.name), file.bytes);
        Console.SetOut(lines);
        lines.WriteLine(SystemInfo.deviceModel + ", " + SystemInfo.processorType + ", Unity " + Application.unityVersion +
#if ENABLE_IL2CPP
                        ", IL2CPP, " +
#else
                        ", Mono, " +
#endif
                        IntPtr.Size * 8 + " bits" + (Debug.isDebugBuild ? ", a development build: do not measure with it" : ""));
        new Thread(() => {
            bool passed = Program.Run(corpora, 100, 200000);
            if (passed) Bench.Run(lines.WriteLine);
            lines.WriteLine(passed ? "finished: all tests passed" : "finished: a test FAILED");
        }, 16 << 20).Start();
    }

    void OnGUI() {
        GUI.skin.label.fontSize = Math.Max(12, Screen.width / 60);
        scroll = GUILayout.BeginScrollView(scroll, GUILayout.Width(Screen.width), GUILayout.Height(Screen.height));
        GUILayout.Label(lines.ToString());
        GUILayout.EndScrollView();
    }
}
