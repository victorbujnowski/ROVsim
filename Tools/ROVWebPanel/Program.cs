// =============================================================================
// Painel web do ROVsim: a "ponte" entre o simulador e o navegador.
//
//   Simulador -> ponte:   UDP 5001        telemetria JSON (10 Hz)
//                         UDP 10001-10004 sensores NMEA (girobússola, atitude, profundímetro, altímetro)
//                         TCP 10010       sensor NMEA do DVL
//   Ponte -> simulador:   TCP 5002        comandos com resposta (MODE, AUTO, CURRENT, TELEMETRY...)
//   Navegador <-> ponte:  HTTP            a página (wwwroot)
//                         WebSocket /ws   estado a 10 Hz para o navegador; comandos de volta
//
// A ponte fala com o simulador SÓ pelas interfaces de rede dele, como um console de superfície real.
// Rodar:  dotnet run --project Tools/ROVWebPanel   (opcional: --sim 192.168.0.10 --port 8080)
//
// OUTRO COMPUTADOR. Dois jeitos:
//   1) A ponte roda no PC do simulador e o outro PC só abre o navegador em http://<IP do simulador>:8080
//      (a ponte escuta em todas as placas de rede).
//   2) A ponte roda no OUTRO PC com --sim <IP do simulador>. Ao conectar no TCP 5002, ela manda
//      "TELEMETRY SUBSCRIBE" e o simulador passa a enviar telemetria e sensores UDP também para este PC.
//      É o que o pacote da página de Releases do GitHub faz (ROVWebPanel.exe + iniciar_painel.cmd).

// =============================================================================

using System.Collections.Concurrent;
using System.Diagnostics;
using System.Globalization;
using System.Net;
using System.Net.Sockets;
using System.Net.WebSockets;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

var simHost = ArgValue(args, "--sim") ?? "127.0.0.1";
var httpPort = int.TryParse(ArgValue(args, "--port"), out var p) ? p : 8080;

// Onde estão as páginas (wwwroot): ao lado do .exe no pacote publicado; na pasta do projeto com "dotnet run"
var exeFolder = AppContext.BaseDirectory;
var contentRoot = Directory.Exists(Path.Combine(exeFolder, "wwwroot")) ? exeFolder : Directory.GetCurrentDirectory();
var builder = WebApplication.CreateBuilder(new WebApplicationOptions { Args = args, ContentRootPath = contentRoot });
// 0.0.0.0 = todas as placas de rede: outro PC da rede local também abre o painel
builder.WebHost.UseUrls($"http://0.0.0.0:{httpPort}");
builder.Logging.SetMinimumLevel(LogLevel.Warning);
var app = builder.Build();

var hub = new PanelHub();
var telemetry = new TelemetryLink(5001);
var sensors = new SensorLinks(simHost, new[] { 10001, 10002, 10003, 10004 }, 10010);
var commands = new CommandLink(simHost, 5002, hub);

var stop = app.Lifetime.ApplicationStopping;
_ = telemetry.RunAsync(stop);
_ = sensors.RunAsync(stop);
_ = commands.RunAsync(stop);

// Estado para todos os navegadores, 10 vezes por segundo
_ = Task.Run(async () =>
{
    while (!stop.IsCancellationRequested)
    {
        try
        {
            var state = new JsonObject
            {
                ["type"] = "state",
                ["sim"] = simHost,
                ["telemetry"] = telemetry.Latest?.DeepClone(),
                ["telemetryAge"] = telemetry.AgeSeconds,
                ["links"] = new JsonObject
                {
                    ["telemetry"] = telemetry.AgeSeconds < 1.0,
                    ["commands"] = commands.Connected,
                    ["dvl"] = sensors.DvlConnected,
                },
                ["sensors"] = sensors.Snapshot(),
            };
            await hub.BroadcastAsync(state.ToJsonString());
        }
        catch (Exception ex)
        {
            // Um erro num ciclo não pode parar o painel inteiro: registra e segue no próximo
            Console.WriteLine($"Erro ao montar o estado: {ex.Message}");
        }
        await Task.Delay(100, stop).ContinueWith(_ => { });
    }
});

app.UseDefaultFiles();
// "no-cache": o navegador pode guardar as páginas, mas pergunta antes se mudaram. Sem isso, depois de
// atualizar o painel ele continuava usando o app.js antigo.
app.UseStaticFiles(new StaticFileOptions
{
    OnPrepareResponse = context => context.Context.Response.Headers.CacheControl = "no-cache",
});
app.UseWebSockets();

app.Map("/ws", async context =>
{
    if (!context.WebSockets.IsWebSocketRequest)
    {
        context.Response.StatusCode = 400;
        return;
    }
    using var socket = await context.WebSockets.AcceptWebSocketAsync();
    var client = hub.Add(socket);
    await hub.SendAsync(client, new JsonObject { ["type"] = "console", ["dir"] = "info", ["text"] = $"Painel conectado à ponte. Simulador em {simHost}." }.ToJsonString());

    // Mensagens do navegador: {"type":"cmd","text":"MODE DEMO"}
    var buffer = new byte[8192];
    try
    {
        while (socket.State == WebSocketState.Open)
        {
            var result = await socket.ReceiveAsync(buffer, stop);
            if (result.MessageType == WebSocketMessageType.Close) break;

            var message = JsonNode.Parse(Encoding.UTF8.GetString(buffer, 0, result.Count));
            if ((string?)message?["type"] == "cmd")
            {
                await commands.SendAsync((string?)message!["text"] ?? "");
            }
        }
    }
    catch (Exception ex) when (ex is WebSocketException or OperationCanceledException or JsonException) { }
    finally
    {
        hub.Remove(client);
    }
});

Console.WriteLine($"Painel do ROVsim (simulador em {simHost}; Ctrl+C para sair)");
Console.WriteLine($"  neste PC:          http://localhost:{httpPort}");
foreach (var address in LocalNetworkAddresses())
{
    Console.WriteLine($"  em outro PC da rede: http://{address}:{httpPort}");
}
app.Run();

static string? ArgValue(string[] args, string name)
{
    var index = Array.IndexOf(args, name);
    return index >= 0 && index + 1 < args.Length ? args[index + 1] : null;
}

// Endereços IPv4 desta máquina na rede local (para mostrar o link que outro PC pode abrir)
static IEnumerable<string> LocalNetworkAddresses() =>
    System.Net.NetworkInformation.NetworkInterface.GetAllNetworkInterfaces()
        .Where(n => n.OperationalStatus == System.Net.NetworkInformation.OperationalStatus.Up
                    && n.NetworkInterfaceType != System.Net.NetworkInformation.NetworkInterfaceType.Loopback)
        .SelectMany(n => n.GetIPProperties().UnicastAddresses)
        .Where(a => a.Address.AddressFamily == AddressFamily.InterNetwork && !IPAddress.IsLoopback(a.Address))
        .Select(a => a.Address.ToString())
        .Distinct();

// =============================================================================
// Navegadores conectados
// =============================================================================

sealed class PanelClient(WebSocket socket)
{
    public WebSocket Socket { get; } = socket;
    // Um WebSocket só aceita um envio por vez: o estado (10 Hz) e as respostas do console não podem se cruzar
    public SemaphoreSlim SendLock { get; } = new(1, 1);
}

sealed class PanelHub
{
    private readonly ConcurrentDictionary<PanelClient, byte> _clients = new();

    public PanelClient Add(WebSocket socket)
    {
        var client = new PanelClient(socket);
        _clients[client] = 0;
        return client;
    }

    public void Remove(PanelClient client) => _clients.TryRemove(client, out _);

    public async Task SendAsync(PanelClient client, string json)
    {
        if (client.Socket.State != WebSocketState.Open) return;
        await client.SendLock.WaitAsync();
        try
        {
            await client.Socket.SendAsync(Encoding.UTF8.GetBytes(json), WebSocketMessageType.Text, true, CancellationToken.None);
        }
        catch (WebSocketException) { }
        finally
        {
            client.SendLock.Release();
        }
    }

    public Task BroadcastAsync(string json) => Task.WhenAll(_clients.Keys.Select(client => SendAsync(client, json)));

    public Task ConsoleAsync(string direction, string text) =>
        BroadcastAsync(new JsonObject { ["type"] = "console", ["dir"] = direction, ["text"] = text }.ToJsonString());
}

// =============================================================================
// Simulador -> ponte: telemetria JSON (UDP 5001)
// =============================================================================

sealed class TelemetryLink(int port)
{
    private readonly Stopwatch _sinceLast = new();
    public JsonNode? Latest { get; private set; }
    // Sem pacote ainda: 999 s (JSON não aceita Infinity, e um valor "infinito" derrubaria o envio de estado)
    public double AgeSeconds => _sinceLast.IsRunning ? _sinceLast.Elapsed.TotalSeconds : 999.0;

    public async Task RunAsync(CancellationToken stop)
    {
        using var udp = new UdpClient(port);
        while (!stop.IsCancellationRequested)
        {
            try
            {
                var packet = await udp.ReceiveAsync(stop);
                var json = JsonNode.Parse(Encoding.UTF8.GetString(packet.Buffer));
                if ((string?)json?["type"] == "telemetry")
                {
                    Latest = json;
                    _sinceLast.Restart();
                }
            }
            catch (OperationCanceledException) { break; }
            catch (JsonException) { }   // pacote quebrado: ignora
            catch (SocketException) { } // no Windows, o UDP pode avisar "porta inacessível": ignora
        }
    }
}

// =============================================================================
// Simulador -> ponte: sensores NMEA (UDP e TCP)
// =============================================================================

sealed class SensorStat
{
    public required string Source { get; init; }
    public string Type = "";
    public long Total;
    public long Invalid;
    public string Last = "";
    public readonly Queue<double> RecentTimes = new(); // instantes das frases dos últimos 2 s, para medir a taxa
}

sealed class SensorLinks(string simHost, int[] udpPorts, int tcpPort)
{
    private readonly ConcurrentDictionary<string, SensorStat> _stats = new();
    private readonly Stopwatch _clock = Stopwatch.StartNew();
    public bool DvlConnected { get; private set; }

    public Task RunAsync(CancellationToken stop) =>
        Task.WhenAll(udpPorts.Select(port => RunUdpAsync(port, stop)).Append(RunTcpAsync(stop)));

    private async Task RunUdpAsync(int port, CancellationToken stop)
    {
        using var udp = new UdpClient(port);
        while (!stop.IsCancellationRequested)
        {
            try
            {
                var packet = await udp.ReceiveAsync(stop);
                Record($"UDP {port}", Encoding.ASCII.GetString(packet.Buffer)); // um datagrama = uma frase
            }
            catch (OperationCanceledException) { break; }
            catch (SocketException) { }
        }
    }

    // TCP é um fluxo: separa as frases pelo fim de linha (o framing do NMEA). Reconecta se o simulador cair.
    private async Task RunTcpAsync(CancellationToken stop)
    {
        while (!stop.IsCancellationRequested)
        {
            try
            {
                using var tcp = new TcpClient();
                await tcp.ConnectAsync(simHost, tcpPort, stop);
                DvlConnected = true;
                using var reader = new StreamReader(tcp.GetStream(), Encoding.ASCII);
                while (await reader.ReadLineAsync(stop) is { } line)
                {
                    Record($"TCP {tcpPort}", line);
                }
            }
            catch (OperationCanceledException) { break; }
            catch (Exception) { }
            DvlConnected = false;
            await Task.Delay(2000, stop).ContinueWith(_ => { });
        }
    }

    private void Record(string source, string sentence)
    {
        sentence = sentence.Trim();
        if (sentence.Length == 0) return;

        var type = sentence.StartsWith('$') ? sentence[1..].Split(',', '*')[0] : "?";
        var stat = _stats.GetOrAdd($"{source} {type}", _ => new SensorStat { Source = source });
        lock (stat)
        {
            stat.Type = type;
            stat.Total++;
            if (!Nmea.IsValid(sentence)) stat.Invalid++;
            stat.Last = sentence;
            var now = _clock.Elapsed.TotalSeconds;
            stat.RecentTimes.Enqueue(now);
            while (stat.RecentTimes.Count > 0 && now - stat.RecentTimes.Peek() > 2.0) stat.RecentTimes.Dequeue();
        }
    }

    public JsonArray Snapshot()
    {
        var now = _clock.Elapsed.TotalSeconds;
        var list = new JsonArray();
        foreach (var stat in _stats.Values.OrderBy(s => s.Source, StringComparer.Ordinal))
        {
            lock (stat)
            {
                while (stat.RecentTimes.Count > 0 && now - stat.RecentTimes.Peek() > 2.0) stat.RecentTimes.Dequeue();
                list.Add(new JsonObject
                {
                    ["source"] = stat.Source,
                    ["type"] = stat.Type,
                    ["name"] = Nmea.SensorName(stat.Type),
                    ["hz"] = stat.RecentTimes.Count / 2.0,
                    ["total"] = stat.Total,
                    ["invalid"] = stat.Invalid,
                    ["last"] = stat.Last,
                    ["fields"] = Nmea.Describe(stat.Last),
                });
            }
        }
        return list;
    }
}

static class Nmea
{
    // Checksum: XOR de todos os caracteres entre '$' e '*'
    public static bool IsValid(string sentence)
    {
        var star = sentence.LastIndexOf('*');
        if (!sentence.StartsWith('$') || star < 0 || star + 3 != sentence.Length) return false;
        byte sum = 0;
        foreach (var c in sentence[1..star]) sum ^= (byte)c;
        return sum.ToString("X2") == sentence[(star + 1)..].ToUpperInvariant();
    }

    public static string SensorName(string type) => type switch
    {
        "HEHDT" => "Girobússola",
        "PRDID" => "Sensor de movimento",
        "VDVBW" => "DVL",
        "PRSMD" => "Profundímetro",
        "SDDPT" => "Altímetro",
        _ => "?",
    };

    // Traduz os campos da frase para o painel (o que cada número significa)
    public static string Describe(string sentence)
    {
        var star = sentence.IndexOf('*');
        if (star < 0) return "";
        var f = sentence[1..star].Split(',');
        string At(int i) => i < f.Length && f[i].Length > 0 ? f[i] : "--";
        return f[0] switch
        {
            "HEHDT" => $"rumo {At(1)}°",
            "PRDID" => $"pitch {At(1)}°  roll {At(2)}°  rumo {At(3)}°",
            "VDVBW" => $"água: {At(1)} / {At(2)} nós   fundo: {At(4)} / {At(5)} nós",
            "PRSMD" => $"profundidade {At(1)} m",
            "SDDPT" => $"altitude {At(1)} m",
            _ => "",
        };
    }
}

// =============================================================================
// Ponte -> simulador: comandos (TCP 5002)
// =============================================================================

sealed class CommandLink(string simHost, int port, PanelHub hub)
{
    private readonly SemaphoreSlim _writeLock = new(1, 1);
    private StreamWriter? _writer;
    public bool Connected { get; private set; }

    public async Task RunAsync(CancellationToken stop)
    {
        while (!stop.IsCancellationRequested)
        {
            try
            {
                using var tcp = new TcpClient();
                await tcp.ConnectAsync(simHost, port, stop);
                var stream = tcp.GetStream();
                _writer = new StreamWriter(stream, new UTF8Encoding(false)) { NewLine = "\n", AutoFlush = true };
                Connected = true;
                await hub.ConsoleAsync("info", $"Conectado aos comandos (TCP {port}).");

                // Pede ao simulador que mande telemetria e sensores UDP para ESTE computador. No mesmo PC
                // não muda nada (127.0.0.1 já recebe); com a ponte em outro PC, é o que faz os dados chegarem.
                await SendSilentlyAsync("TELEMETRY SUBSCRIBE");

                // Cada linha que chega é uma resposta (OK/ERR) ou a mensagem de boas-vindas
                using var reader = new StreamReader(stream, Encoding.UTF8);
                while (await reader.ReadLineAsync(stop) is { } line)
                {
                    if (line.StartsWith("OK TELEMETRY SUBSCRIBE")) continue; // resposta da inscrição automática
                    await hub.ConsoleAsync("in", line);
                }
            }
            catch (OperationCanceledException) { break; }
            catch (Exception) { }
            if (Connected) await hub.ConsoleAsync("info", "Conexão de comandos perdida. Tentando de novo...");
            Connected = false;
            _writer = null;
            await Task.Delay(2000, stop).ContinueWith(_ => { });
        }
    }

    public async Task SendAsync(string command)
    {
        command = command.Trim();
        if (command.Length == 0) return;
        if (_writer is null)
        {
            await hub.ConsoleAsync("info", $"Sem conexão com o simulador: \"{command}\" não foi enviado.");
            return;
        }
        await hub.ConsoleAsync("out", command);
        await SendSilentlyAsync(command);
    }

    // Envia sem mostrar no console do painel
    private async Task SendSilentlyAsync(string command)
    {
        var writer = _writer;
        if (writer is null) return;
        await _writeLock.WaitAsync();
        try { await writer.WriteLineAsync(command); }
        catch (Exception) { }
        finally { _writeLock.Release(); }
    }
}

