# HurlingGame

A Windows-first Unreal Engine C++ project for a hurling practice prototype.

## Setup

Use Epic's Unreal Engine 5.7.4 and Visual Studio 2022 Build Tools 17.14 with the C++ workload (MSVC 14.44), a Windows 11 SDK (10.0.22621.0 or newer), and the .NET Framework 4.8 SDK and targeting pack. VS Code is the project source editor; it does not replace the Microsoft compiler.

From the repository root in PowerShell:

```powershell
& 'C:\Program Files\Epic Games\UE_5.7\Engine\Build\BatchFiles\Build.bat' HurlingGameEditor Win64 Development "-Project=$((Resolve-Path .\HurlingGame.uproject).Path)" -WaitMutex
```

Open `HurlingGame.uproject` in Unreal Editor after building. To regenerate VS Code project files, use **Tools > Refresh Visual Studio Code Project** in the editor.