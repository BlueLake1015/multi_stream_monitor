#!/usr/bin/env python3
"""Writes the projects in vs/ and both Visual Studio solutions from the lists of files in the CMakeLists.txt.

usage: gen_vs_projects.py [--check]     --check: only tells whether they are up to date
"""
import pathlib
import re
import sys
import uuid

root = pathlib.Path(__file__).resolve().parent.parent
space = uuid.UUID("6d1c4d4e-6d73-4d6d-8000-6d756c746931")
version = re.search(r"project\(MultiStreamMonitor VERSION ([\d.]+)", (root / "CMakeLists.txt").read_text(encoding="utf-8"))[1]


def guid(name):
    return "{" + str(uuid.uuid5(space, name)).upper() + "}"


def sources(directory, target):
    text = (root / directory / "CMakeLists.txt").read_text(encoding="utf-8")
    body = re.search(rf"add_library\({target} STATIC\s([^)]*)\)", text)[1]
    return [f"{directory}/{name}" for name in body.split()]


# name, type, files, projects it needs, properties
projects = [
    ("MsmCore", "StaticLibrary", sources("core", "MsmCore"), [], {"MsmUseFFmpeg": "true"}),
    ("MsmUi", "StaticLibrary", sources("app", "MsmUi"), ["MsmCore"], {"MsmUseFFmpeg": "true", "MsmUseQt": "true"}),
    ("MultiStreamMonitor", "Application", ["app/src/main.cpp", "app/resources/msm.rc", "app/resources/msm.manifest"], ["MsmCore", "MsmUi"],
     {"MsmUseFFmpeg": "true", "MsmUseQt": "true", "MsmDeployQt": "true", "MsmWindows": "true", "GenerateManifest": "false"}),
    ("msm-probe", "Application", ["tools/msm_probe.cpp"], ["MsmCore"], {"MsmUseFFmpeg": "true"}),
] + [(name, "Application", [f"tests/{name}.cpp"], ["MsmCore", "MsmUi"], {"MsmUseFFmpeg": "true", "MsmUseQt": "true", "MsmUseQtTest": "true"})
     for name in ("test_core", "test_streams", "test_ui")
] + [(name, "DynamicLibrary", ["tests/fake_gpu.c"], [], {"TargetName": target, "OutDir": "$(OutDir)test_gpu\\"})
     for name, target in (("fake_cuda", "nvcuda"), ("fake_nvcuvid", "nvcuvid"))]
beside = {"test_streams": ["fake_cuda", "fake_nvcuvid"]}  # are built before, but not linked


def kind(path):
    return {".cpp": "ClCompile", ".c": "ClCompile", ".rc": "ResourceCompile", ".manifest": "None"}.get(pathlib.Path(path).suffix, "ClInclude")


def windows(path):
    return "..\\" + path.replace("/", "\\")


def project(name, type_, files, needs, properties):
    items = ""
    for k in ("ClInclude", "ClCompile", "ResourceCompile", "None"):
        lines = "".join(f'    <{k} Include="{windows(f)}" />\n' for f in files if kind(f) == k)
        if lines:
            items += f"  <ItemGroup>\n{lines}  </ItemGroup>\n"
    if needs:
        only = "      <LinkLibraryDependencies>false</LinkLibraryDependencies>\n"
        items += "  <ItemGroup>\n" + "".join(
            f'    <ProjectReference Include="{n}.vcxproj">\n      <Project>{guid(n)}</Project>\n{only if n not in needs else ""}    </ProjectReference>\n'
            for n in needs + beside.get(name, [])) + "  </ItemGroup>\n"
    configurations = "".join(f"""    <ProjectConfiguration Include="{c}|x64">
      <Configuration>{c}</Configuration>
      <Platform>x64</Platform>
    </ProjectConfiguration>
""" for c in ("Debug", "Release"))
    late = ("GenerateManifest", "TargetName", "OutDir")  # these replace what Msm.props or Visual Studio have set
    extra = "".join(f"    <{k}>{v}</{k}>\n" for k, v in properties.items() if k not in late)
    lines = "".join(f"    <{k}>{v}</{k}>\n" for k, v in properties.items() if k in late)
    manifest = f"  <PropertyGroup>\n{lines}  </PropertyGroup>\n" if lines else ""
    return f"""<?xml version="1.0" encoding="utf-8"?>
<Project DefaultTargets="Build" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup Label="ProjectConfigurations">
{configurations}  </ItemGroup>
  <PropertyGroup Label="Globals">
    <VCProjectVersion>17.0</VCProjectVersion>
    <Keyword>Win32Proj</Keyword>
    <ProjectGuid>{guid(name)}</ProjectGuid>
    <RootNamespace>{name.replace("-", "_")}</RootNamespace>
    <WindowsTargetPlatformVersion>10.0</WindowsTargetPlatformVersion>
{extra}  </PropertyGroup>
  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.Default.props" />
  <!-- The toolset of the Visual Studio that opens the project: v143 in 2022, v145 in 2026 -->
  <PropertyGroup Label="Configuration">
    <ConfigurationType>{type_}</ConfigurationType>
    <PlatformToolset>$(DefaultPlatformToolset)</PlatformToolset>
    <CharacterSet>Unicode</CharacterSet>
    <UseDebugLibraries Condition="'$(Configuration)'=='Debug'">true</UseDebugLibraries>
    <UseDebugLibraries Condition="'$(Configuration)'=='Release'">false</UseDebugLibraries>
  </PropertyGroup>
  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.props" />
  <ImportGroup Label="PropertySheets">
    <Import Project="$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props" Condition="exists('$(UserRootDir)\\Microsoft.Cpp.$(Platform).user.props')" Label="LocalAppDataPlatform" />
    <Import Project="Msm.props" />
  </ImportGroup>
{manifest}{items}  <Import Project="$(VCTargetsPath)\\Microsoft.Cpp.targets" />
  <Import Project="Msm.targets" />
</Project>
"""


def filters(files):
    names = {"ClInclude": "Header Files", "ClCompile": "Source Files", "ResourceCompile": "Resource Files", "None": "Resource Files"}
    used = sorted({names[kind(f)] for f in files})
    head = "".join(f'    <Filter Include="{n}">\n      <UniqueIdentifier>{guid(n).lower()}</UniqueIdentifier>\n    </Filter>\n' for n in used)
    items = "".join(f'    <{kind(f)} Include="{windows(f)}">\n      <Filter>{names[kind(f)]}</Filter>\n    </{kind(f)}>\n' for f in files)
    return f"""<?xml version="1.0" encoding="utf-8"?>
<Project ToolsVersion="4.0" xmlns="http://schemas.microsoft.com/developer/msbuild/2003">
  <ItemGroup>
{head}  </ItemGroup>
  <ItemGroup>
{items}  </ItemGroup>
</Project>
"""


def solution(studio, exact):
    cpp, folder = "{8BC9CEB8-8B4A-11D0-8D11-00A0C91BC942}", "{2150E333-8FDC-42A3-9474-1A3956D46DE8}"
    tests = [p[0] for p in projects if p[0].startswith(("test_", "fake_"))]
    # The first project is the one that starts with F5
    ordered = sorted(projects, key=lambda p: p[0] != "MultiStreamMonitor")
    text = f"\nMicrosoft Visual Studio Solution File, Format Version 12.00\n# Visual Studio Version {studio}\n"
    text += f"VisualStudioVersion = {exact}\nMinimumVisualStudioVersion = 17.0.31903.59\n"
    for name, *_ in ordered:
        text += f'Project("{cpp}") = "{name}", "vs\\{name}.vcxproj", "{guid(name)}"\nEndProject\n'
    text += f'Project("{folder}") = "Tests", "Tests", "{guid("folder Tests")}"\nEndProject\n'
    text += "Global\n\tGlobalSection(SolutionConfigurationPlatforms) = preSolution\n\t\tDebug|x64 = Debug|x64\n\t\tRelease|x64 = Release|x64\n\tEndGlobalSection\n"
    text += "\tGlobalSection(ProjectConfigurationPlatforms) = postSolution\n"
    for name, *_ in ordered:
        for c in ("Debug", "Release"):
            text += f"\t\t{guid(name)}.{c}|x64.ActiveCfg = {c}|x64\n\t\t{guid(name)}.{c}|x64.Build.0 = {c}|x64\n"
    text += "\tEndGlobalSection\n\tGlobalSection(SolutionProperties) = preSolution\n\t\tHideSolutionNode = FALSE\n\tEndGlobalSection\n"
    text += "\tGlobalSection(NestedProjects) = preSolution\n" + "".join(f"\t\t{guid(t)} = {guid('folder Tests')}\n" for t in tests)
    text += f"\tEndGlobalSection\n\tGlobalSection(ExtensibilityGlobals) = postSolution\n\t\tSolutionGuid = {guid('solution')}\n\tEndGlobalSection\nEndGlobal\n"
    return text


files = {}
for p in projects:
    files[f"vs/{p[0]}.vcxproj"] = project(*p)
    files[f"vs/{p[0]}.vcxproj.filters"] = filters(p[2])
files["MultiStreamMonitor_vs2022.sln"] = solution(17, "17.14.36015.10")
files["MultiStreamMonitor_vs2026.sln"] = solution(18, "18.0.11205.157")

stale = []
for name, text in files.items():
    data = b"\xef\xbb\xbf" + text.replace("\n", "\r\n").encode()
    path = root / name
    # git may have changed the line ends
    if not path.exists() or path.read_bytes().replace(b"\r\n", b"\n") != data.replace(b"\r\n", b"\n"):
        stale.append(name)
        if "--check" not in sys.argv:
            path.write_bytes(data)
stale += [f"vs/{p.name} (not needed any more)" for p in (root / "vs").glob("*.vcxproj*") if f"vs/{p.name}" not in files]
for file, pattern in (("vs/Msm.props", r"<MsmVersion>([\d.]+)<"), ("app/resources/msm.rc", r'"ProductVersion", "([\d.]+)"')):
    found = re.search(pattern, (root / file).read_text(encoding="utf-8-sig"))[1]
    if found != version:
        stale.append(f"{file}: version {found} instead of {version}")
if "--check" in sys.argv and stale:
    sys.exit("Not up to date, run scripts/gen_vs_projects.py:\n  " + "\n  ".join(stale))
print("\n".join(stale) or "Up to date")
