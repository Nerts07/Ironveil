using System;
using UnityEditor;
using UnityEditor.Build;
using UnityEditor.Build.Reporting;
using UnityEditor.SceneManagement;
using UnityEngine;
using UnityEngine.Rendering;

/// <summary>Builds the Windows game from the command line. See scripts/build-unity-test.sh.</summary>
public static class ArenaBuild
{
    public static void Windows() => Build(BuildTarget.StandaloneWindows64, "Ironveil Arena.exe");

    /// <summary>The same game as a normal Mac app, to compare pictures and speed with.</summary>
    public static void Mac() => Build(BuildTarget.StandaloneOSX, "Ironveil Arena.app");

    static void Build(BuildTarget target, string name)
    {
        PlayerSettings.companyName = "Ironveil";
        PlayerSettings.productName = "Ironveil Arena";
        PlayerSettings.colorSpace = ColorSpace.Linear;
        PlayerSettings.fullScreenMode = FullScreenMode.FullScreenWindow;
        PlayerSettings.resizableWindow = true;
        PlayerSettings.runInBackground = true;
        PlayerSettings.SetScriptingBackend(NamedBuildTarget.Standalone, ScriptingImplementation.Mono2x);
        // Both APIs in one build. The game is started with -force-d3d11 or -force-d3d12.
        PlayerSettings.SetUseDefaultGraphicsAPIs(BuildTarget.StandaloneWindows64, false);
        PlayerSettings.SetGraphicsAPIs(BuildTarget.StandaloneWindows64,
            new[] { GraphicsDeviceType.Direct3D11, GraphicsDeviceType.Direct3D12 });

        var scene = EditorSceneManager.NewScene(NewSceneSetup.EmptyScene, NewSceneMode.Single);
        new GameObject("Arena").AddComponent<Arena>();
        const string path = "Assets/Arena.unity";
        EditorSceneManager.SaveScene(scene, path);

        var output = Environment.GetEnvironmentVariable("ARENA_OUTPUT");
        var result = BuildPipeline.BuildPlayer(new BuildPlayerOptions
        {
            scenes = new[] { path },
            locationPathName = output + "/" + name,
            target = target,
            options = BuildOptions.None,
        });
        Debug.Log($"ARENA BUILD {result.summary.result} errors={result.summary.totalErrors} size={result.summary.totalSize}");
        if (result.summary.result != BuildResult.Succeeded) EditorApplication.Exit(1);
    }
}
