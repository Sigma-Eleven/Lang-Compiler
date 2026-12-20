param(
    [string]$Exe = "build\bin\Release\lang.exe",
    [string]$BuildDir = "build",
    [string]$OutDir = "docs\course_design\screenshots"
)

$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing

$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    $exePath = (Resolve-Path -LiteralPath $Exe).Path
    $buildPath = (Resolve-Path -LiteralPath $BuildDir).Path
    if (-not [System.IO.Path]::IsPathRooted($OutDir)) {
        $OutDir = Join-Path $root $OutDir
    }
    New-Item -ItemType Directory -Path $OutDir -Force | Out-Null

    function Invoke-Captured {
        param(
            [string]$DisplayCommand,
            [scriptblock]$Action
        )
        $output = (& $Action 2>&1 | Out-String).TrimEnd()
        if ($LASTEXITCODE -ne 0) {
            throw "Command failed ($LASTEXITCODE): $DisplayCommand`n$output"
        }
        return [pscustomobject]@{
            Command = "PS> $DisplayCommand"
            Output = $output
        }
    }

    function New-ConsoleImage {
        param(
            [string]$Path,
            [string]$Title,
            [object[]]$Sections
        )

        $rows = New-Object System.Collections.Generic.List[object]
        foreach ($section in $Sections) {
            $rows.Add([pscustomobject]@{ Text = $section.Command; IsCommand = $true })
            foreach ($line in ($section.Output -replace "`r", "" -split "`n")) {
                $rows.Add([pscustomobject]@{ Text = $line; IsCommand = $false })
            }
            $rows.Add([pscustomobject]@{ Text = ""; IsCommand = $false })
        }

        $width = 1360
        $lineHeight = 24
        $height = [Math]::Max(260, 96 + ($rows.Count * $lineHeight))
        $bitmap = New-Object System.Drawing.Bitmap($width, $height)
        $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
        $graphics.TextRenderingHint = [System.Drawing.Text.TextRenderingHint]::ClearTypeGridFit
        $graphics.Clear([System.Drawing.Color]::FromArgb(18, 20, 24))

        $titleFont = New-Object System.Drawing.Font(
            "Consolas", 22, [System.Drawing.FontStyle]::Bold, [System.Drawing.GraphicsUnit]::Pixel)
        $textFont = New-Object System.Drawing.Font(
            "Consolas", 16, [System.Drawing.FontStyle]::Regular, [System.Drawing.GraphicsUnit]::Pixel)
        $titleBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(235, 240, 248))
        $commandBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(104, 211, 145))
        $outputBrush = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(210, 216, 226))

        $graphics.DrawString($Title, $titleFont, $titleBrush, 24, 18)
        $graphics.DrawLine(
            (New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(58, 64, 75))),
            24, 56, $width - 24, 56)

        $y = 72
        foreach ($row in $rows) {
            $brush = if ($row.IsCommand) { $commandBrush } else { $outputBrush }
            $graphics.DrawString($row.Text, $textFont, $brush, 24, $y)
            $y += $lineHeight
        }

        $bitmap.Save($Path, [System.Drawing.Imaging.ImageFormat]::Png)
        $graphics.Dispose()
        $bitmap.Dispose()
        $titleFont.Dispose()
        $textFont.Dispose()
        $titleBrush.Dispose()
        $commandBrush.Dispose()
        $outputBrush.Dispose()
    }

    $build = Invoke-Captured "cmake --build build --config Release --parallel 4" {
        & cmake --build $buildPath --config Release --parallel 4
    }
    $tests = Invoke-Captured "ctest --test-dir build -C Release --output-on-failure" {
        & ctest --test-dir $buildPath -C Release --output-on-failure
    }
    New-ConsoleImage (Join-Path $OutDir "01_build_and_ctest.png") `
        "Lang Compiler - Release build and CTest" @($build, $tests)

    $tokens = Invoke-Captured ".\build\bin\Release\lang.exe --tokens examples\compiler\expression.gen" {
        & $exePath --tokens examples\compiler\expression.gen
    }
    New-ConsoleImage (Join-Path $OutDir "02_tokens.png") `
        "Lang Compiler - Lexical analysis (--tokens)" @($tokens)

    $ast = Invoke-Captured ".\build\bin\Release\lang.exe --ast examples\compiler\expression.gen" {
        & $exePath --ast examples\compiler\expression.gen
    }
    New-ConsoleImage (Join-Path $OutDir "03_ast.png") `
        "Lang Compiler - Syntax analysis (--ast)" @($ast)

    $ir = Invoke-Captured ".\build\bin\Release\lang.exe --emit-ir examples\compiler\control_flow.gen" {
        & $exePath --emit-ir examples\compiler\control_flow.gen
    }
    New-ConsoleImage (Join-Path $OutDir "04_emit_ir.png") `
        "Lang Compiler - Three-address code (--emit-ir)" @($ir)

    $json = Invoke-Captured ".\build\bin\Release\lang.exe examples\in\e1.gen --pretty" {
        & $exePath examples\in\e1.gen --pretty
    }
    New-ConsoleImage (Join-Path $OutDir "05_json_output.png") `
        "Lang Compiler - Interpreter JSON mode" @($json)
}
finally {
    Pop-Location
}
