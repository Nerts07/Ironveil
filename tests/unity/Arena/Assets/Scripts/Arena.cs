using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using UnityEngine;

/// <summary>
/// A small game: roll the ball, collect coins, avoid the red cubes. Move with WASD or the arrow keys.
///
/// Options for tests:
///   -autoplay         the game plays itself
///   -seconds N        quit after N seconds
///   -report FOLDER    write report.txt and screenshots there
///   -at X,Y           put the window there, so that several games can be seen at once
///   -lag FILE         show the number of each picture as a colour in the corner, and write down when each began.
///                     tests/tools/input_lag.py compares that with the screen
/// </summary>
public class Arena : MonoBehaviour
{
    const float Half = 14f;
    const int EnemyCount = 12, CoinCount = 8, CrateCount = 60;

    readonly List<Rigidbody> enemies = new List<Rigidbody>();
    readonly List<Transform> coins = new List<Transform>();
    readonly List<float> frameTimes = new List<float>();
    readonly List<float> windowTimes = new List<float>();
    Rigidbody player;
    AudioSource speaker;
    AudioClip coinSound, hitSound;
    Texture2D checker;
    Shader shader;
    StreamWriter report, lag;
    string folder;
    bool autoplay;
    float limit, started, nextLine = 10f, lastCoin;
    double lastFrame;
    Vector3 wander;
    int score, hits, errors, shots;
    bool still = true;  // the world waits until its first picture, so that pictures from different systems can be compared
    double audioStart;
    // Seconds at which to save a picture: at the start, then spread over a ten-minute run.
    readonly float[] pictureTimes = { 2f, 6f, 60f, 300f, 590f };

    void Start()
    {
        var words = Environment.GetCommandLineArgs();
        string Value(string name)
        {
            int index = Array.IndexOf(words, name);
            return index >= 0 && index + 1 < words.Length ? words[index + 1] : null;
        }
        autoplay = words.Contains("-autoplay");
        if (float.TryParse(Value("-seconds"), out var seconds)) limit = seconds;
        folder = Value("-report");
        var at = Value("-at")?.Split(',');
        if (at != null) Screen.MoveMainWindowTo(Screen.mainWindowDisplayInfo, new Vector2Int(int.Parse(at[0]), int.Parse(at[1])));
        if (Value("-lag") != null)
        {
            lag = new StreamWriter(Value("-lag"));
            QueryPerformanceFrequency(out long frequency);
            lag.Write($"frequency {frequency}\n");
        }
        if (folder != null)
        {
            Directory.CreateDirectory(folder);
            report = new StreamWriter(Path.Combine(folder, "report.txt")) { AutoFlush = true };
        }
        Application.logMessageReceived += (message, trace, type) =>
        {
            if (type == LogType.Log || type == LogType.Warning) return;
            errors++;
            Write($"ERROR {type}: {message}");
        };
        Application.runInBackground = true;
        QualitySettings.vSyncCount = 1;

        UnityEngine.Random.InitState(7);
        Time.timeScale = folder == null ? 1 : 0;
        Build();
        started = Time.realtimeSinceStartup;
        audioStart = AudioSettings.dspTime;
        Write($"api={SystemInfo.graphicsDeviceType} version=\"{SystemInfo.graphicsDeviceVersion}\" " +
              $"gpu=\"{SystemInfo.graphicsDeviceName}\" screen={Screen.width}x{Screen.height} " +
              $"shaderLevel={SystemInfo.graphicsShaderLevel} compute={SystemInfo.supportsComputeShaders}");
    }

    // The clock that all programs share. Unity's own ones begin with the game. Only for -lag, which needs Windows.
    [System.Runtime.InteropServices.DllImport("kernel32")] static extern bool QueryPerformanceCounter(out long time);
    [System.Runtime.InteropServices.DllImport("kernel32")] static extern bool QueryPerformanceFrequency(out long frequency);

    // MARK: The world

    void Build()
    {
        shader = Resources.Load<Shader>("ArenaLit");
        checker = new Texture2D(256, 256, TextureFormat.RGBA32, true) { anisoLevel = 8 };
        for (int y = 0; y < 256; y++)
            for (int x = 0; x < 256; x++)
                checker.SetPixel(x, y, ((x / 32 + y / 32) & 1) == 0 ? Color.white : new Color(0.72f, 0.76f, 0.8f));
        checker.Apply(true);

        Shape(PrimitiveType.Cube, new Vector3(0, -0.5f, 0), new Vector3(Half * 2, 1, Half * 2), new Color(0.35f, 0.45f, 0.55f), 14);
        foreach (var side in new[] { Vector3.left, Vector3.right, Vector3.forward, Vector3.back })
        {
            bool alongX = side.x == 0;
            Shape(PrimitiveType.Cube, side * Half + Vector3.up, alongX ? new Vector3(Half * 2, 2, 0.5f) : new Vector3(0.5f, 2, Half * 2),
                  new Color(0.25f, 0.3f, 0.36f), 6);
        }
        for (int i = 0; i < CrateCount; i++)
        {
            var crate = Shape(PrimitiveType.Cube, Place(1f + i % 3), Vector3.one * 0.9f, new Color(0.75f, 0.55f, 0.3f), 1);
            crate.AddComponent<Rigidbody>().mass = 0.4f;
        }
        for (int i = 0; i < EnemyCount; i++)
        {
            var enemy = Shape(PrimitiveType.Cube, Place(1f), Vector3.one * 1.2f, new Color(0.9f, 0.15f, 0.12f), 1, 0.3f);
            enemies.Add(enemy.AddComponent<Rigidbody>());
        }
        for (int i = 0; i < CoinCount; i++)
        {
            var coin = Shape(PrimitiveType.Cylinder, Place(0.8f), new Vector3(0.9f, 0.06f, 0.9f), new Color(1f, 0.75f, 0.1f), 1, 0.6f);
            Destroy(coin.GetComponent<Collider>());
            coins.Add(coin.transform);
        }
        var ball = Shape(PrimitiveType.Sphere, Vector3.up, Vector3.one * 1.3f, new Color(0.2f, 0.65f, 1f), 2);
        player = ball.AddComponent<Rigidbody>();
        player.maxAngularVelocity = 30;

        var sun = new GameObject("Sun").AddComponent<Light>();
        sun.type = LightType.Directional;
        sun.shadows = LightShadows.Soft;
        sun.intensity = 1.1f;
        sun.transform.rotation = Quaternion.Euler(50, -35, 0);
        for (int i = 0; i < 3; i++)
        {
            var lamp = new GameObject("Lamp").AddComponent<Light>();
            lamp.type = LightType.Point;
            lamp.range = 12;
            lamp.intensity = 2;
            lamp.color = Color.HSVToRGB(i / 3f, 0.6f, 1);
            lamp.transform.position = new Vector3(Mathf.Cos(i * 2.1f) * 8, 4, Mathf.Sin(i * 2.1f) * 8);
        }
        RenderSettings.ambientLight = new Color(0.3f, 0.34f, 0.4f);

        var view = new GameObject("Camera") { tag = "MainCamera" }.AddComponent<Camera>();
        view.backgroundColor = new Color(0.07f, 0.09f, 0.12f);
        view.clearFlags = CameraClearFlags.SolidColor;
        view.gameObject.AddComponent<AudioListener>();
        speaker = gameObject.AddComponent<AudioSource>();
        speaker.volume = 0.25f;
        coinSound = Tone("coin", 0.18f, 880, 1320);
        hitSound = Tone("hit", 0.25f, 180, 90);
    }

    GameObject Shape(PrimitiveType type, Vector3 position, Vector3 size, Color color, float tiling, float glow = 0)
    {
        var shape = GameObject.CreatePrimitive(type);
        shape.transform.position = position;
        shape.transform.localScale = size;
        var material = new Material(shader) { color = color, mainTexture = checker };
        material.mainTextureScale = Vector2.one * tiling;
        material.SetFloat("_Glow", glow);
        shape.GetComponent<Renderer>().material = material;
        return shape;
    }

    static Vector3 Place(float height) =>
        new Vector3(UnityEngine.Random.Range(-Half + 2, Half - 2), height, UnityEngine.Random.Range(-Half + 2, Half - 2));

    static AudioClip Tone(string name, float length, float from, float to)
    {
        const int rate = 44100;
        var samples = new float[(int)(length * rate)];
        float phase = 0;
        for (int i = 0; i < samples.Length; i++)
        {
            float t = i / (float)samples.Length;
            phase += 2 * Mathf.PI * Mathf.Lerp(from, to, t) / rate;
            samples[i] = Mathf.Sin(phase) * (1 - t);
        }
        var clip = AudioClip.Create(name, samples.Length, 1, rate, false);
        clip.SetData(samples, 0);
        return clip;
    }

    // MARK: Playing

    void FixedUpdate()
    {
        var wish = autoplay ? Autopilot() : new Vector3(Input.GetAxis("Horizontal"), 0, Input.GetAxis("Vertical"));
        player.AddForce(Vector3.ClampMagnitude(wish, 1) * 14f);
        foreach (var enemy in enemies)
            enemy.AddForce((player.position - enemy.position).normalized * 4f);
        if (player.position.y < -5) player.position = Vector3.up * 2;
    }

    Vector3 Autopilot()
    {
        var target = coins.OrderBy(coin => (coin.position - player.position).sqrMagnitude).First().position;
        var wish = (target - player.position).normalized;
        foreach (var enemy in enemies)
        {
            var away = player.position - enemy.position;
            if (away.magnitude < 3.5f) wish += away.normalized * (3.5f - away.magnitude) * 0.5f;
        }
        wish.y = 0;
        // Stuck behind crates: roll somewhere else for a while, with a small hop to get free.
        if (Time.time - lastCoin > 4)
        {
            if (Time.frameCount % 45 == 0)
            {
                wander = Quaternion.Euler(0, UnityEngine.Random.Range(0, 360), 0) * Vector3.forward;
                if (player.position.y < 1) player.AddForce(Vector3.up * 5, ForceMode.VelocityChange);
            }
            wish = wander + wish * 0.4f;
        }
        return wish;
    }

    void Update()
    {
        if (lag != null)
        {
            // Unity has just looked for input.
            QueryPerformanceCounter(out long time);
            lag.Write($"{Time.frameCount} 0 {time} {time} {time} {time}\n");
        }
        float now = Time.realtimeSinceStartup - started;
        // Real time between frames. Time.unscaledDeltaTime follows the display's reports, which hid slow frames.
        double clock = Time.realtimeSinceStartupAsDouble;
        if (now > 3) { frameTimes.Add((float)(clock - lastFrame)); windowTimes.Add((float)(clock - lastFrame)); }
        lastFrame = clock;

        foreach (var coin in coins)
        {
            coin.rotation = Quaternion.Euler(90, Time.time * 120, 0);
            if ((coin.position - player.position).magnitude > 1.3f) continue;
            coin.position = Place(0.8f);
            score++;
            lastCoin = Time.time;
            speaker.PlayOneShot(coinSound);
        }
        foreach (var enemy in enemies)
        {
            if ((enemy.position - player.position).magnitude > 1.35f) continue;
            enemy.position = Place(1f);
            hits++;
            speaker.PlayOneShot(hitSound);
        }
        var view = Camera.main.transform;
        var goal = player.position * 0.6f + new Vector3(0, 15, -15);
        view.position = still ? goal : Vector3.Lerp(view.position, goal, 0.05f);
        view.LookAt(player.position * 0.6f);

        if (now >= nextLine) { Line(now); nextLine += 10; }
        if (folder != null && shots < pictureTimes.Length && now >= pictureTimes[shots])
            ScreenCapture.CaptureScreenshot(Path.Combine(folder, $"picture-{pictureTimes[shots++]:000}s.png"));
        if (still && (shots > 0 && now > 2.5f || folder == null)) { still = false; Time.timeScale = 1; }
        if (Input.GetKeyDown(KeyCode.Escape) || (limit > 0 && now >= limit)) Finish(now);
    }

    void OnGUI()
    {
        if (lag != null)
        {
            // The same colours as in tests/windows/input_lag.cpp.
            float Step(int value) => ((value & 7) * 32 + 16) / 255f;
            GUI.color = new Color(Step(0), Step(Time.frameCount), Step(Time.frameCount >> 3));
            GUI.DrawTexture(new Rect(0, 60, 160, 160), Texture2D.whiteTexture, ScaleMode.StretchToFill, false);
            GUI.color = Color.white;
        }
        var style = new GUIStyle(GUI.skin.label) { fontSize = 26, fontStyle = FontStyle.Bold };
        GUI.Label(new Rect(20, 14, 900, 40), $"Coins {score}    Hits {hits}    {SystemInfo.graphicsDeviceType}", style);
    }

    // MARK: Report

    void Line(float now)
    {
        if (windowTimes.Count == 0) return;
        Write($"t={now:0} fps={windowTimes.Count / windowTimes.Sum():0.0} worst={windowTimes.Max() * 1000:0.0}ms " +
              $"coins={score} hits={hits} audio={AudioSettings.dspTime - audioStart:0.0}s " +
              $"memory={GC.GetTotalMemory(false) / 1048576f:0.0}MB errors={errors}");
        windowTimes.Clear();
    }

    void Finish(float now)
    {
        lag?.Dispose();
        lag = null;
        if (report == null) { Application.Quit(); return; }
        var sorted = frameTimes.OrderBy(time => time).ToArray();
        float At(float share) => sorted[Mathf.Min(sorted.Length - 1, (int)(sorted.Length * share))] * 1000;
        Write($"RESULT seconds={now:0.0} frames={sorted.Length} fps={sorted.Length / sorted.Sum():0.0} " +
              $"median={At(0.5f):0.0}ms p99={At(0.99f):0.0}ms p999={At(0.999f):0.0}ms worst={sorted.Last() * 1000:0.0}ms " +
              $"slow={sorted.Count(time => time > 0.05f)} coins={score} hits={hits} pictures={shots} errors={errors}");
        Write("DONE");
        report.Dispose();
        report = null;
        Application.Quit();
    }

    void Write(string line) { report?.WriteLine(line); }
}
