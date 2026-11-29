#!/usr/bin/env python3
# manifest consistency suite: prove glue, descriptor table and preview stubs agree with the corpus (§13.2, BDG-07)

import os
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CORPUS = ROOT / "tests" / "manifests"
BUILD = Path(os.environ.get("ALBOR_BUILD_DIR", ".build-debug"))


@dataclass
class PropertyDecl:
    name: str
    cpp_type: str


@dataclass
class SignalDecl:
    name: str
    parameters: list[tuple[str, str]] = field(default_factory=list)


@dataclass
class ComponentDecl:
    name: str
    properties: list[PropertyDecl] = field(default_factory=list)
    signals: list[SignalDecl] = field(default_factory=list)
    role: str = ""
    overrides: dict[str, str] = field(default_factory=dict)


@dataclass
class RecordDecl:
    name: str
    fields: list[PropertyDecl] = field(default_factory=list)
    key: str = ""


@dataclass
class ManifestDecl:
    module: str
    components: list[ComponentDecl] = field(default_factory=list)
    records: list[RecordDecl] = field(default_factory=list)


def driver(name: str) -> Path:
    # resolve the driver the configured build produced, with the windows suffix
    path = BUILD if BUILD.is_absolute() else ROOT / BUILD
    executable = path / "tools" / name / name
    if executable.is_file():
        return executable
    windows = Path(str(executable) + ".exe")
    if windows.is_file():
        return windows
    raise SystemExit("error: no driver at " + str(executable) + ", configure and build the debug preset first")


def cpp_type(written: str) -> str:
    # translate a written type with the closed mapping the glue generator uses (§11.2)
    scalars = {"bool": "bool", "int": "int", "float": "float", "string": "std::string", "color": "Color", "image": "std::shared_ptr<const ImageResource>"}
    if written in scalars:
        return scalars[written]
    if written.startswith("vector<") and written.endswith(">"):
        return "std::vector<" + cpp_type(written[7:-1]) + ">"
    if written.startswith("Snapshot<") and written.endswith(">"):
        return "std::shared_ptr<const " + written[9:-1] + ">"
    raise ValueError("untranslatable manifest type " + written)


def parse_manifest(path: Path) -> ManifestDecl:
    # read the corpus manifest, which is the source of truth for every surface (§11.2)
    lines = [line.strip() for line in path.read_text(encoding="utf-8").splitlines() if not line.strip().startswith("//")]
    manifest = ManifestDecl(module=path.stem)
    component = None
    record = None
    in_preview = False
    for line in lines:
        if not line:
            continue
        if line == "}":
            # a closing brace leaves the preview before it leaves the declaration (§11.2)
            if in_preview:
                in_preview = False
            else:
                component = None
                record = None
            continue
        matched = re.fullmatch(r"record\s+(\w+)\s*\{", line)
        if matched:
            record = RecordDecl(name=matched.group(1))
            manifest.records.append(record)
            continue
        matched = re.fullmatch(r"native\s+component\s+(\w+)\s*\{", line)
        if matched:
            component = ComponentDecl(name=matched.group(1))
            manifest.components.append(component)
            continue
        if re.fullmatch(r"preview\s*\{", line):
            in_preview = True
            continue
        matched = re.fullmatch(r"(in|inout)\s+property<(.+)>\s+(\w+)(?:\s*:\s*(.+))?;", line)
        if matched and component:
            component.properties.append(PropertyDecl(name=matched.group(3), cpp_type=cpp_type(matched.group(2))))
            continue
        matched = re.fullmatch(r"signal\s+(\w+)\s*\(([^)]*)\)\s*;", line)
        if matched and component:
            signal = SignalDecl(name=matched.group(1))
            for parameter in [entry.strip() for entry in matched.group(2).split(",") if entry.strip()]:
                parts = parameter.split()
                signal.parameters.append((cpp_type(parts[0]), parts[1]))
            component.signals.append(signal)
            continue
        matched = re.fullmatch(r'semantic\s+role\s*:\s*"([^"]+)"\s*;', line)
        if matched and component:
            component.role = matched.group(1)
            continue
        matched = re.fullmatch(r"(\w+)\s*:\s*([^;]+);", line)
        if matched and in_preview and component:
            # the driver decodes a quoted override, which the stub then re-emits as a literal (§11.2)
            value = matched.group(2).strip()
            component.overrides[matched.group(1)] = value[1:-1] if value.startswith('"') and value.endswith('"') else value
            continue
        matched = re.fullmatch(r"(\w+)\s*:\s*([^;=]+?)(?:\s*=\s*[^;]+)?;", line)
        if matched and record:
            # a field type stops before its default, which the stub checks separately (§11.2)
            record.fields.append(PropertyDecl(name=matched.group(1), cpp_type=cpp_type(matched.group(2).strip())))
            if matched.group(1) == "key":
                record.key = matched.group(1)
    return manifest


def run_driver(executable: Path, arguments: list[str]) -> None:
    # run a driver from the repository root and name its output when it refuses the corpus (§13.2)
    result = subprocess.run([str(executable)] + arguments, cwd=ROOT, capture_output=True, text=True)
    if result.returncode != 0:
        print(result.stdout, file=sys.stderr)
        print(result.stderr, file=sys.stderr)
        raise SystemExit("error: " + executable.name + " refused the corpus")


def generate(scratch: Path, codegen: Path, glue_driver: Path) -> tuple[dict[str, str], dict[str, str]]:
    # run the glue driver once per module, which emits facades and preview stubs (§11.2)
    glue_dir = scratch / "glue"
    glue_dir.mkdir()
    manifests = sorted(CORPUS.glob("*.ui-manifest"))
    for manifest in manifests:
        run_driver(glue_driver, ["--input", str(manifest.relative_to(ROOT)), "--output", str(glue_dir)])
    # run codegen over the host with every module, which emits from the descriptor table (§13.2)
    ui_dir = scratch / "ui"
    ui_dir.mkdir()
    arguments = ["--input", "tests/manifests/consistency_host.ui", "--output", str(ui_dir)]
    for manifest in manifests:
        arguments.extend(["--manifest", str(manifest.relative_to(ROOT))])
    run_driver(codegen, arguments)
    # read both surfaces from disk, so the comparison never reads a driver's promise instead of its bytes (§13.2)
    glue_files = {str(path.relative_to(glue_dir)): path.read_text(encoding="utf-8") for path in glue_dir.rglob("*") if path.is_file()}
    ui_files = {str(path.relative_to(ui_dir)): path.read_text(encoding="utf-8") for path in ui_dir.rglob("*") if path.is_file()}
    return glue_files, ui_files


def compare(manifests: list[ManifestDecl], glue_files: dict[str, str], ui_files: dict[str, str]) -> list[str]:
    # collect every disagreement, so one run reports the whole drift (§13.2)
    errors = []
    glue = "\n".join(glue_files.values())
    descriptor = "\n".join(ui_files.values())
    expected_components = {component.name for manifest in manifests for component in manifest.components}
    extra_components = set(re.findall(r"class\s+(\w+)\s*:\s*public Widget", glue)) - expected_components
    if extra_components:
        errors.append("glue emitted undeclared components " + ", ".join(sorted(extra_components)))
    extra_factories = set(re.findall(r"create_(\w+)\(engine\)", descriptor)) - expected_components
    if extra_factories:
        errors.append("descriptor emitted undeclared components " + ", ".join(sorted(extra_factories)))
    expected_previews = {component.name for manifest in manifests for component in manifest.components if component.overrides}
    extra_previews = set(re.findall(r"class\s+(\w+)_Preview", glue)) - expected_previews
    if extra_previews:
        errors.append("glue emitted undeclared preview stubs " + ", ".join(sorted(extra_previews)))
    for manifest in manifests:
        for component in manifest.components:
            check_component(component, manifest.module, glue, descriptor, errors)
        for record in manifest.records:
            check_record(record, glue, descriptor, errors)
    return errors


def check_component(component: ComponentDecl, module: str, glue: str, descriptor: str, errors: list[str]) -> None:
    # require the facade class and factory the manifest declared, which a ui element resolves (§11.2)
    if "class " + component.name + " : public Widget" not in glue:
        errors.append("glue omits component " + component.name)
    if "create_" + component.name + "(BindingEngine* engine)" not in glue:
        errors.append("glue omits factory " + component.name)
    # require the factory call the descriptor emits, which proves the catalog carried the construction (§11.2)
    if "create_" + component.name + "(engine)" not in descriptor:
        errors.append("descriptor omits factory " + component.name)
    if module + "/" not in descriptor:
        errors.append("descriptor omits the module " + module)
    facade = re.search(r"class\s+" + re.escape(component.name) + r"\s*:\s*public Widget\s*\{(.*?)\n    \};", glue, re.S)
    if facade is None:
        errors.append("glue omits the facade body of " + component.name)
        return
    emitted_properties = set(re.findall(r"virtual void set_(\w+)\(", facade.group(1)))
    if emitted_properties != {entry.name for entry in component.properties}:
        errors.append("glue disagrees on the properties of " + component.name)
    emitted_signals = set(re.findall(r"void set_on_(\w+)\(", facade.group(1)))
    if emitted_signals != {entry.name for entry in component.signals}:
        errors.append("glue disagrees on the signals of " + component.name)
    for prop in component.properties:
        check_property(component, prop, glue, descriptor, errors)
    for signal in component.signals:
        check_signal(component, signal, glue, descriptor, errors)
    if component.role and 'return "' + component.role + '";' not in glue:
        errors.append("glue disagrees on the role of " + component.name)
    if component.overrides:
        check_preview(component, glue, errors)


def check_property(component: ComponentDecl, prop: PropertyDecl, glue: str, descriptor: str, errors: list[str]) -> None:
    setter = "set_" + prop.name + "(" + prop.cpp_type + " value)"
    if setter not in glue:
        errors.append("glue disagrees on " + component.name + "." + prop.name)
    if prop.cpp_type + " " + prop.name + "() const" not in glue:
        errors.append("glue omits the read of " + component.name + "." + prop.name)
    sink = re.compile(r"Property<" + re.escape(prop.cpp_type) + r"> m_sink_\d+_" + re.escape(prop.name) + r";")
    if sink.search(descriptor) is None:
        errors.append("descriptor disagrees on " + component.name + "." + prop.name)


def check_signal(component: ComponentDecl, signal: SignalDecl, glue: str, descriptor: str, errors: list[str]) -> None:
    slot = "std::function<void(" + ", ".join(cpp for cpp, _ in signal.parameters) + ")>"
    if "set_on_" + signal.name + "(" + slot not in glue:
        errors.append("glue disagrees on the slot of " + component.name + "." + signal.name)
    typed = ", ".join(cpp + " " + name for cpp, name in signal.parameters)
    if "emit_" + signal.name + "(" + typed + ")" not in glue:
        errors.append("glue disagrees on the raiser of " + component.name + "." + signal.name)
    handler = re.search(r"handle_\d+_" + re.escape(signal.name) + r"\(([^)]*)\)", descriptor)
    if handler is None or not all(cpp + " " + name in handler.group(1) for cpp, name in signal.parameters):
        errors.append("descriptor disagrees on " + component.name + "." + signal.name)


def check_preview(component: ComponentDecl, glue: str, errors: list[str]) -> None:
    stub = "class " + component.name + "_Preview"
    if stub not in glue:
        errors.append("glue omits the preview stub of " + component.name)
        return
    body = re.search(r"class\s+" + re.escape(component.name) + r"_Preview[^{]*\{(.*?)\n    \};", glue, re.S)
    if body is None:
        errors.append("glue omits the preview stub body of " + component.name)
        return
    emitted = set(re.findall(r"void set_(\w+)\(", body.group(1)))
    if emitted != {entry.name for entry in component.properties}:
        errors.append("preview stub disagrees on the properties of " + component.name)
    for prop in component.properties:
        if "void set_" + prop.name + "(" + prop.cpp_type + " value) override;" not in glue:
            errors.append("preview stub disagrees on " + component.name + "." + prop.name)
        if prop.cpp_type + " " + prop.name + "() const override;" not in glue:
            errors.append("preview stub omits the read of " + component.name + "." + prop.name)
    types = {prop.name: prop.cpp_type for prop in component.properties}
    for name, value in component.overrides.items():
        initializer = re.search(r"m_" + re.escape(name) + r"\{([^;]*)\};", glue)
        if initializer is None:
            errors.append("preview stub omits the override " + component.name + "." + name)
            continue
        expected = '"' + value + '"' if types.get(name) == "std::string" else value
        if types.get(name) == "Color":
            expected = "Color::"
        if expected not in initializer.group(1):
            errors.append("preview stub disagrees on the value of " + component.name + "." + name)


def check_record(record: RecordDecl, glue: str, descriptor: str, errors: list[str]) -> None:
    block = re.search(r"struct\s+" + re.escape(record.name) + r"\s*\{(.*?)\};", glue, re.S)
    if block is None:
        errors.append("glue omits record " + record.name)
        return
    field_names = set(re.findall(r"^\s*[\w:<>,\s]+?\s+(\w+)(?: = [^;]+)?;", block.group(1), re.M))
    expected_fields = {entry.name for entry in record.fields}
    if field_names != expected_fields:
        errors.append("glue disagrees on the fields of " + record.name)
    for entry in record.fields:
        if re.search(r"^\s*" + re.escape(entry.cpp_type) + r"\s+" + re.escape(entry.name) + r"(?: = [^;]+)?;", block.group(1), re.M) is None:
            errors.append("glue disagrees on " + record.name + "." + entry.name)
        if "item." + entry.name not in descriptor:
            errors.append("descriptor omits the field " + record.name + "." + entry.name)
    if record.key:
        if "// the " + record.key + " field, which carries the identity" not in glue:
            errors.append("glue omits the key of " + record.name)
        if "ItemKey(item." + record.key + ")" not in descriptor:
            errors.append("descriptor omits the key of " + record.name)


def self_check(manifests: list[ManifestDecl], glue_files: dict[str, str], ui_files: dict[str, str]) -> list[str]:
    # plant one drift per surface, which proves the comparison reads every side rather than only the manifest (§13.2)
    failures = []
    surfaces = (("preview stub", glue_files, lambda path, text: path.endswith("_preview.h")), ("glue facade", glue_files, lambda path, text: ": public Widget" in text), ("glue record", glue_files, lambda path, text: re.search(r"struct\s+\w+\s*\{", text) is not None), ("descriptor", ui_files, lambda path, text: path.endswith("consistency_host.cpp")))
    for label, files, selects in surfaces:
        # blank one generated unit of the surface, leaving the others intact
        drifted = dict(files)
        target = next((path for path, text in drifted.items() if selects(path, text)), None)
        if target is None:
            failures.append("no " + label + " was generated, so the corpus cannot cover that surface")
            continue
        drifted[target] = ""
        if label == "descriptor":
            passed = not compare(manifests, glue_files, drifted)
        else:
            passed = not compare(manifests, drifted, ui_files)
        if passed:
            failures.append("a blank " + label + " still passed the comparison")
    # inject undeclared members, which proves a one-way presence check cannot pass (§11.2)
    facade = next((path for path, text in glue_files.items() if ": public Widget" in text), None)
    if facade is None:
        failures.append("no facade was generated, so the corpus cannot check extra declarations")
        return failures
    for label, line in (("accessor", "        virtual void set_legacy_probe(float value) = 0;\n"), ("slot", "        void set_on_legacy(std::function<void()> handler);\n")):
        injected = dict(glue_files)
        injected[facade] = injected[facade].replace("    public:\n", "    public:\n" + line, 1)
        if not compare(manifests, injected, ui_files):
            failures.append("an undeclared " + label + " still passed the comparison")
    return failures


def main() -> None:
    # require every corpus file, so a missing fixture cannot read as a pass (§13.2)
    for name in ("consistency_records.ui-manifest", "consistency_widgets.ui-manifest", "consistency_host.ui"):
        if not (CORPUS / name).is_file():
            raise SystemExit("error: missing corpus file " + name)
    codegen = driver("albor-codegen")
    glue_driver = driver("albor-manifest-glue")
    manifests = [parse_manifest(path) for path in sorted(CORPUS.glob("*.ui-manifest"))]
    if len(manifests) < 2:
        raise SystemExit("error: the corpus must carry at least two modules")
    with tempfile.TemporaryDirectory(prefix="albor-manifest-consistency-") as scratch:
        glue_files, ui_files = generate(Path(scratch), codegen, glue_driver)
        errors = compare(manifests, glue_files, ui_files)
        errors.extend(self_check(manifests, glue_files, ui_files))
    for error in errors:
        print("error: " + error, file=sys.stderr)
    if errors:
        raise SystemExit(1)
    records = sum(len(manifest.records) for manifest in manifests)
    components = sum(len(manifest.components) for manifest in manifests)
    previews = sum(1 for manifest in manifests for component in manifest.components if component.overrides)
    plural = "" if previews == 1 else "s"
    # report the corpus that was actually read, so an edit cannot leave a stale count in the log (§13.2)
    print(f"manifest consistency: ok ({len(manifests)} modules, {records} records, {components} components, {previews} preview stub{plural}, planted drifts rejected)")


if __name__ == "__main__":
    main()
