# Prépare la musique jouée par le menu HOME de la 3DS quand MistyFile est choisi.
# Lit un MP3, WAV, M4A ou FLAC et écrit 3ds\cia\musique.wav : 32 kHz, stéréo, 16 bits, 3 secondes au
# plus (limite de la console), fondu à la fin et volume réglé. Rien à installer : Windows lit le fichier.
#
# Ce fichier part sur GitHub et dans les releases : n'utilisez qu'une musique dont vous avez les droits.
#
# Usage : powershell -ExecutionPolicy Bypass -File tools\make_banner_sound.ps1 "C:\...\musique.mp3" [-Start 1.5]
#   -Start : début de l'extrait en secondes, compté à partir du premier son (0 par défaut).
param([Parameter(Mandatory = $true)][string]$Source, [double]$Start = 0, [string]$Output = "")

$ErrorActionPreference = "Stop"
if (-not (Test-Path -LiteralPath $Source -PathType Leaf)) { Write-Host "ERREUR : fichier introuvable : $Source" -ForegroundColor Red; exit 1 }
$Source = (Resolve-Path -LiteralPath $Source).ProviderPath
if (-not $Output) { $Output = Join-Path (Split-Path -Parent $PSScriptRoot) "3ds\cia\musique.wav" }

Add-Type -AssemblyName System.Runtime.WindowsRuntime
$null = [Windows.Storage.StorageFile, Windows.Storage, ContentType = WindowsRuntime]
$null = [Windows.Media.Transcoding.MediaTranscoder, Windows.Media, ContentType = WindowsRuntime]
$null = [Windows.Media.MediaProperties.MediaEncodingProfile, Windows.Media, ContentType = WindowsRuntime]
$methods = [WindowsRuntimeSystemExtensions].GetMethods() | Where-Object { $_.Name -eq "AsTask" -and $_.GetParameters().Count -eq 1 }
function Wait-Operation($operation, [Type]$type) {
    $m = ($methods | Where-Object { $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0].MakeGenericMethod($type)
    $task = $m.Invoke($null, @($operation)); $task.Wait(); $task.Result
}
function Wait-Progress($operation, [Type]$type) {
    $m = ($methods | Where-Object { $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncActionWithProgress`1' })[0].MakeGenericMethod($type)
    $m.Invoke($null, @($operation)).Wait()
}

Add-Type -TypeDefinition @'
using System;
using System.IO;
public static class BannerSound {
    const int Rate = 32000;
    const double Length = 2.95, Fade = 0.45, Peak = 0.84, MaxGain = 8.0;
    // Échantillons du WAV (stéréo 16 bits), quel que soit l'ordre de ses blocs.
    static short[] Read(string path) {
        byte[] d = File.ReadAllBytes(path);
        for (int at = 12; at + 8 <= d.Length; ) {
            long size = BitConverter.ToUInt32(d, at + 4);
            if (d[at] == 'd' && d[at + 1] == 'a' && d[at + 2] == 't' && d[at + 3] == 'a') {
                int bytes = (int)Math.Min(size, d.Length - at - 8) & ~3;
                short[] s = new short[bytes / 2];
                Buffer.BlockCopy(d, at + 8, s, 0, bytes);
                return s;
            }
            at = (int)Math.Min(int.MaxValue, at + 8 + size + (size & 1));
        }
        throw new Exception("son illisible");
    }
    public static string Make(string wav, string output, double start) {
        short[] s = Read(wav);
        int top = 0;
        foreach (short v in s) top = Math.Max(top, Math.Abs((int)v));
        if (top < 50) throw new Exception("le fichier est muet");
        int first = 0;  // silence du début retiré
        while (Math.Abs((int)s[first]) < top / 50) ++first;
        first = first / 2 + (int)(start * Rate);
        int frames = Math.Min(s.Length / 2 - first, (int)(Length * Rate));
        if (frames < Rate / 10) throw new Exception("rien a jouer a partir de ce debut");
        double peak = 1;
        for (int i = first * 2; i < (first + frames) * 2; ++i) peak = Math.Max(peak, Math.Abs((int)s[i]));
        double gain = Math.Min(MaxGain, Peak * 32767 / peak);
        int fade = Math.Min(frames, (int)(Fade * Rate)), attack = Rate / 250;
        byte[] pcm = new byte[frames * 4];
        for (int i = 0; i < frames; ++i) {
            double g = gain * Math.Min(1.0, (double)i / attack);
            int left = frames - 1 - i;
            if (left < fade) g *= 0.5 - 0.5 * Math.Cos(Math.PI * left / fade);
            for (int c = 0; c < 2; ++c) BitConverter.GetBytes((short)Math.Round(s[(first + i) * 2 + c] * g)).CopyTo(pcm, i * 4 + c * 2);
        }
        using (BinaryWriter w = new BinaryWriter(File.Create(output))) {
            w.Write(new[] { 'R', 'I', 'F', 'F' }); w.Write(36 + pcm.Length); w.Write(new[] { 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ' });
            w.Write(16); w.Write((short)1); w.Write((short)2); w.Write(Rate); w.Write(Rate * 4); w.Write((short)4); w.Write((short)16);
            w.Write(new[] { 'd', 'a', 't', 'a' }); w.Write(pcm.Length); w.Write(pcm);
        }
        return string.Format("{0:0.00} s, volume x{1:0.0}", (double)frames / Rate, gain);
    }
}
'@

$folder = Join-Path ([IO.Path]::GetTempPath()) ("mistyfile-son-" + [Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory $folder | Out-Null
try {
    $in = Wait-Operation ([Windows.Storage.StorageFile]::GetFileFromPathAsync($Source)) ([Windows.Storage.StorageFile])
    $dir = Wait-Operation ([Windows.Storage.StorageFolder]::GetFolderFromPathAsync($folder)) ([Windows.Storage.StorageFolder])
    $out = Wait-Operation ($dir.CreateFileAsync("son.wav")) ([Windows.Storage.StorageFile])
    $wav = [Windows.Media.MediaProperties.MediaEncodingProfile]::CreateWav([Windows.Media.MediaProperties.AudioEncodingQuality]::High)
    $wav.Audio.SampleRate = 32000; $wav.Audio.ChannelCount = 2; $wav.Audio.BitsPerSample = 16; $wav.Audio.Bitrate = 1024000
    $transcoder = New-Object Windows.Media.Transcoding.MediaTranscoder
    $ready = Wait-Operation ($transcoder.PrepareFileTranscodeAsync($in, $out, $wav)) ([Windows.Media.Transcoding.PrepareTranscodeResult])
    if (-not $ready.CanTranscode) { throw "Windows ne sait pas lire ce fichier ($($ready.FailureReason))" }
    Wait-Progress ($ready.TranscodeAsync()) ([double])
    $info = [BannerSound]::Make((Join-Path $folder "son.wav"), $Output, $Start)
    Write-Host "Musique prête : $Output ($info)" -ForegroundColor Green
} catch {
    Write-Host "ERREUR : $($_.Exception.GetBaseException().Message)" -ForegroundColor Red
    exit 1
} finally {
    Remove-Item -Recurse -Force $folder
}
