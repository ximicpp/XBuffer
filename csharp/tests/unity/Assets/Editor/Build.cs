using UnityEditor;
using UnityEditor.Build.Reporting;
using UnityEngine;

// The players to test with, compiled by IL2CPP as games ship them:
//   Unity -batchmode -quit -projectPath csharp/tests/unity -executeMethod Build.Android
// or the menu XBuffer. They are written to Build/.
public static class Build {
    [MenuItem("XBuffer/Build for Android (arm64)")]
    public static void Android() {
        PlayerSettings.Android.targetArchitectures = AndroidArchitecture.ARM64;
        Player(BuildTargetGroup.Android, BuildTarget.Android, "Build/xbuffer-tests.apk");
    }

    // An Xcode project; signing and installing it is done there.
    [MenuItem("XBuffer/Build for iOS")]
    public static void iOS() => Player(BuildTargetGroup.iOS, BuildTarget.iOS, "Build/xbuffer-tests-ios");

    static void Player(BuildTargetGroup group, BuildTarget target, string path) {
        PlayerSettings.SetScriptingBackend(group, ScriptingImplementation.IL2CPP);
        PlayerSettings.SetApplicationIdentifier(group, "com.ximicpp.xbuffer.tests");
        PlayerSettings.productName = "XBuffer tests";
        // Without a scene the open one is built; Runner needs none.
        var report = BuildPipeline.BuildPlayer(new BuildPlayerOptions {
            scenes = new string[0], locationPathName = path, targetGroup = group, target = target });
        if (report.summary.result != BuildResult.Succeeded) throw new UnityException("the build failed");
        Debug.Log("built " + path);
    }
}
