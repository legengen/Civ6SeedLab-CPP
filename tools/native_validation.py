"""离线验证入口。采集需要外部 Seed Scout，重放只需要 Python 标准库和 C++ 探针。"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess
import sys

from scout_reference import ITERATION_HASH, OPEN_MAPS
from variant_catalog import CITIES, MAX_CITY_COUNT


INPUT = "map seed size temperature world_age rainfall sea_level resources start ley game_seed leader ai minors".split()
SIZES = {0: (44, 26), 1: (60, 38), 2: (74, 46), 3: (84, 54), 4: (96, 60), 5: (106, 66)}
MAP = "terrain continent river_w_flow river_nw_flow river_ne_flow feature coastal_lowland resource calls state".split()
START = "leaders fertility seats start_calls start_state minors start_resource".split()
CELLS = set(MAP[:-2] + ["fertility", "start_resource"])
VARIANT_FIELDS = {"exclude_wonders", "exclude_city_states"}
WONDERS = set(range(6, 30)) | set(range(36, 46))
CITY_STATES = tuple(CITIES)


def validate(case):
    if not isinstance(case, dict) or set(case) - VARIANT_FIELDS != set(INPUT):
        raise ValueError("样本字段必须完整且无多余项：" + " ".join(INPUT))
    if not re.fullmatch("[a-z]+", case["map"]) or not re.fullmatch("RANDOM|LEADER_[A-Z0-9_]+", case["leader"]):
        raise ValueError("地图或领袖键名无效")
    limits = {k: (1, 3) for k in INPUT[3:9]}
    limits.update(size=(0, 5), rainfall=(1, 4), ley=(0, 1), ai=(1, 19), minors=(0, 24),
                  seed=(-2**31, 2**31 - 1), game_seed=(-2**31, 2**31 - 1))
    for k, (lo, hi) in limits.items():
        if type(case[k]) is not int or not lo <= case[k] <= hi:
            raise ValueError(f"{k} 应为 {lo} 到 {hi} 之间的整数")
    for key, typ, pool in (("exclude_wonders", int, WONDERS), ("exclude_city_states", str, CITY_STATES)):
        values = case.get(key, [])
        if (not isinstance(values, list) or any(type(v) is not typ or v not in pool for v in values)
                or len(set(values)) != len(values)):
            raise ValueError(f"{key} 必须为有效且不重复的列表")
    if len(CITY_STATES) - len(case.get("exclude_city_states", [])) < case["minors"]:
        raise ValueError("可用城邦数不足")
    if VARIANT_FIELDS.intersection(case) and case["minors"] > MAX_CITY_COUNT[case["size"]]:
        raise ValueError("超过该地图尺寸的城邦上限")
    digest = sha256(json.dumps(case, sort_keys=True).encode()).hexdigest()[:12]
    return f"{case['map']}-{case['seed']}-{digest}"


def probe_input(case):
    validate(case)
    fields = [str(case[k]) for k in INPUT]
    if VARIANT_FIELDS.intersection(case):
        fields.append(str(sum(1 << i for i in case.get("exclude_wonders", []))))
        fields.extend(c for c in CITY_STATES if c not in case.get("exclude_city_states", []))
    return " ".join(fields) + "\n"


class SeatOverlap(ValueError):
    """完整落点中的跨阵营同格：仍可逐层对照，不可通过开局验收。"""


def check_layers(case, data):
    w, h = SIZES[case["size"]]
    variants = bool(VARIANT_FIELDS.intersection(case))
    if (data["width"], data["height"]) != (w, h):
        raise ValueError("尺寸与设置不符")
    for key in CELLS:
        if len(data[key]) != w * h:
            raise ValueError(f"{key} 图层不完整")
    if len(data["leaders"]) != case["ai"] + 1 or len(data["seats"]) != len(data["leaders"]):
        raise ValueError("未生成完整主文明席位")
    if len(data["minors"]) != case["minors"]:
        raise ValueError("未生成指定数量的城邦位置")
    if variants:
        keys = data["minor_keys"]
        if (len(keys) != case["minors"] or len(set(keys)) != len(keys)
                or not set(keys) <= set(CITY_STATES) - set(case.get("exclude_city_states", []))
                or sorted(data["minor_seats"]) != sorted(data["minors"])):
            raise ValueError("城邦身份或落点不完整")
        if set(data["feature"]).intersection(case.get("exclude_wonders", [])):
            raise ValueError("已禁用的自然奇观仍然出现")
    for occupied in (data["seats"], data["minors"]):
        if len(set(occupied)) != len(occupied) or any(not 0 <= i < w * h for i in occupied):
            raise ValueError("位置重复或超出地图")
    overlap = set(data["seats"]).intersection(data["minors"])
    if overlap:
        raise SeatOverlap(f"城邦与主文明同格 {sorted(overlap)}")


def compare(case, ref, cpp):
    invalid = []
    for name, data in (("参考", ref), ("C++", cpp)):
        try:
            check_layers(case, data)
        except SeatOverlap as exc:
            invalid.append(f"{name}：{exc}")
    w = ref["width"]
    variants = bool(VARIANT_FIELDS.intersection(case))
    diffs = {}
    for key in MAP + START + (["minor_keys", "minor_seats", "game_state"] if variants else []):
        a, b = ref[key], cpp[key]
        if key == "minors":
            # 此项只比较坐标集合；扩展样本另核验身份与逐席落点。
            a, b = sorted(set(a) - set(b)), sorted(set(b) - set(a))
        if a == b:
            continue
        if isinstance(a, list):
            indices = [i for i, (x, y) in enumerate(zip(a, b, strict=True)) if x != y]
            i = indices[0]
            diff = {"count": len(indices), "index": i, "reference": a[i], "cpp": b[i]}
            if key in CELLS:
                diff["xy"] = [i % w, i // w]
            if key == "minors":
                diff = {"count": len(a), "only_reference": a, "only_cpp": b}
        else:
            diff = {"count": 1, "reference": a, "cpp": b}
        diffs[key] = diff
    result = {"map_ok": not any(k in diffs for k in MAP), "ok": not (diffs or invalid), "diff": diffs}
    if invalid:
        result["invalid"] = "；".join(invalid)
    return result


def execute(cmd, inputs):
    result = subprocess.run(cmd, input=inputs.encode(), capture_output=True, timeout=300)
    if result.returncode:
        raise RuntimeError(f"子进程退出 {result.returncode}：" + result.stderr.decode("utf-8", errors="replace")[-1500:])
    return json.loads(result.stdout)


def check_snapshot(case, snapshot):
    source = snapshot["source"]
    if source.get("wrap_x", True) != (case["map"] not in OPEN_MAPS):
        raise ValueError("参考快照的东西环绕设置不符合该地图")
    if snapshot["case"] != case or source["native_draws"] <= 0:
        raise ValueError("参考快照设置不匹配或缺少原生分形记录")
    if source.get("sha256", {}).get("iteration") != ITERATION_HASH:
        raise ValueError("参考快照使用了不同的 Lua 遍历规则，请重新采集")
    if VARIANT_FIELDS.intersection(case) and tuple(source.get("city_states", [])) != CITY_STATES:
        raise ValueError("城邦池或定义顺序不一致，不能用当前 XP2 配置核对")


def run(case, args):
    name = validate(case)
    path = args.out / (name + ".json")
    row = {"case": case, "ok": False, "map_ok": False}
    try:
        if args.replay:
            snapshot = json.loads(path.read_bytes())
        else:
            cmd = [sys.executable, "-B", "-X", "utf8", Path(__file__).with_name("scout_reference.py"),
                   args.scout.resolve(), args.game_dir or ""]
            if args.leader_values:
                cmd.append(args.leader_values.resolve())
            snapshot = execute(cmd, json.dumps(case))
        check_snapshot(case, snapshot)
        if not args.replay:
            path.write_text(json.dumps(snapshot, separators=(",", ":")), encoding="utf-8")
        row["source"] = snapshot["source"]
        cpp = execute([args.probe.resolve()], probe_input(case))
        row.update(compare(case, snapshot["layers"], cpp))
    except (OSError, subprocess.SubprocessError, KeyError, TypeError, ValueError, RuntimeError) as exc:
        row["error"] = str(exc)
    info = row.get("error", " ".join(f"{k}={d['count']}" for k, d in row.get("diff", {}).items()))
    if row.get("invalid"):
        info = f"{row['invalid']} {info}".rstrip()
    print(f"{name}  {'通过' if row['ok'] else '失败'}  {info}", flush=True)
    return row


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cases", type=Path, help="测试参数 JSON 数组")
    parser.add_argument("--probe", type=Path, required=True, help="构建生成的 native_probe")
    parser.add_argument("--out", type=Path, required=True, help="本机快照和报告目录")
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--scout", type=Path, help="可信的外部 Seed Scout 源码根目录，每次重新采集")
    mode.add_argument("--replay", action="store_true", help="仅重放已有快照，不加载游戏")
    parser.add_argument("--game-dir", type=Path, help="本机游戏根目录，默认由 Seed Scout 查找")
    parser.add_argument("--leader-values", type=Path, help="采集时使用匹配的原版存档或日志中记录的领袖池顺序")
    parser.add_argument("--jobs", type=int, default=1, help="并发进程数")
    args = parser.parse_args()
    if args.replay and args.leader_values:
        parser.error("重放时不能替换原快照的领袖池")
    cases = json.loads(args.cases.read_bytes())
    if not isinstance(cases, list) or not cases or args.jobs < 1:
        parser.error("需要至少一组样本和一个进程")
    try:
        if len(set(map(validate, cases))) != len(cases):
            parser.error("存在重复样本")
    except (TypeError, ValueError) as exc:
        parser.error(str(exc))
    args.out.mkdir(exist_ok=True, parents=True)
    with ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda case: run(case, args), cases))
    report = args.out / "report.json"
    report.write_text(json.dumps(rows, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    ok = sum(row["ok"] for row in rows)
    print(f"天然地图 {sum(row['map_ok'] for row in rows)}/{len(rows)}，全部字段 {ok}/{len(rows)}，报告 {report}")
    return 0 if ok == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
