#!/usr/bin/env bash
# 鲲鹏超节点连线校验

# 判定规则
#   physical-port-id == port编号（port 0 - port 8）
#   physical-port-status=up 且 remote-slot 有效，才算节点间连线
#   ubpu 只与对端相同平面的ubpu 互连

# 用法：
#   bash ./check_topology.sh

set -uo pipefail

# 预期拓扑表: key为"小 slot 号-大 slot 号"，value 为" port 编号"
declare -A expected_topology=(
    [1-2]=1 [1-3]=4 [1-4]=5 [1-5]=7 [1-6]=6 [1-7]=3 [1-8]=2
    [2-3]=5 [2-4]=4 [2-5]=2 [2-6]=7 [2-7]=6 [2-8]=3
    [3-4]=1 [3-5]=3 [3-6]=2 [3-7]=7 [3-8]=6
    [4-5]=6 [4-6]=3 [4-7]=2 [4-8]=7
    [5-6]=1 [5-7]=4 [5-8]=5
    [6-7]=5 [6-8]=4
    [7-8]=1
)

#   JSON —— 存放本机的topology信息的JSON文件
#   TSV —— 存放 jq 处理后的端口数据
JSON=""
while [ $# -gt 0 ]; do
    case "$1" in
        -h|--help)
            echo "用法：bash ./check_topology.sh [-j JSON_FILE]"
            exit 0
            ;;
        -j|--json)
            JSON="${2:-}"
            shift
            ;;
        *)
            echo "错误：未知参数 $1" >&2
            exit 1
            ;;
    esac
    shift
done

TMP=$(mktemp)
TSV=$(mktemp)
trap "rm -f $TMP $TSV" EXIT

if [ -z "$JSON" ]; then
    if ! echo -e "display lingqu-topology/nodes" | mdcli --noninteractive \
        | sed -n '/^{/,$p' > "$TMP"; then
        echo "错误：获取topology信息失败" >&2
        exit 2
    fi
    JSON="$TMP"
fi

# ---------- 用 jq 处理 JSON 文件，提取端口数据 ----------
# 输出 TSV 的列文件顺序如下：
# $1 slot | $2 ubpu | $3 physical-port-id | $4 physical-port-status |
# $5 remote-slot | $6 remote-ubpu | $7 remote-physical-port-id | $8 interface-name
if ! jq -r '
    .node[] |
    .slot as $s | .ubpu as $u |
    ."physical-ports"."physical-port"[] |
    [$s, $u, ."physical-port-id", ."physical-port-status",
     ."remote-slot", ."remote-ubpu", ."remote-physical-port-id",
     ."interface-name"] | @tsv
' "${JSON}" > $TSV; then
    echo "错误：JSON 解析失败" >&2
    exit 2
fi

if [ ! -s "$TSV" ]; then
    echo "错误：JSON 解析结果为空" >&2
    exit 2
fi

# ---------- 把 TSV 读进关联数组 ----------
# 端口级信息： key = "slot, ubpu, physical-port-id"
#   PM_STATUS —— 端口状态，up/down
#   PM_REMOTE —— 远程节点，- 为无
#   PM_RU —— 远程ubpu，- 为无
#   PM_RP —— 远程端口，- 为无
# 连线级信息： key = "小节点,ubpu,大节点"
#   UP_PORT —— 连线端口，- 为无
#   UP_IF —— 连线接口名，- 为无
#   UP_LOCAL —— 本地节点，- 为无
#   UP_REMOTE —— 远程节点，- 为无
#   UP_RP —— 远程端口，- 为无
# 节点集合
#   SEEN —— 记录json文件的本地节点连接，即使端口是down，也会记录
#   REF —— 在 remote-slot 中出现的节点，只有端口up才会记录
#   PLANES —— 所有平面（ubpu）
#   INV —— 参与校验的所有节点 = SEEN U REF
declare -A PM_STATUS PM_REMOTE PM_RU PM_RP
declare -A UP_PORT UP_IF UP_LOCAL UP_REMOTE UP_RP
declare -A SEEN REF PLANES INV

OK=()
ERR=()
UNKNOW=()

while IFS=$'\t' read -r s u portid status rs ru rp ifname; do
    key="$s,$u,$portid"  # 节点id,socketid,portid
    PM_STATUS[$key]="$status"
    PM_REMOTE[$key]="$rs"
    PM_RU[$key]="$ru"
    PM_RP[$key]="$rp"
    SEEN[$s]=1

    if [ "$status" == "down" ] && [ -n "$rs" ] && [ "$rs" != "-" ]; then
        ERR+=("slot$s ubpu$u port$portid($ifname) 状态为down，但有remote-slot $rs")
    fi

    if [ "$status" == "up" ] && [ -n "$rs" ] && [ "$rs" != "-" ]; then
        a=$s
        b=$rs
        if (( a > b )); then t=$a; a=$b; b=$t; fi
        ck="$a,$u,$b"  # 节点id,socketid,节点id，确保小节点在前

        if [ -n "${UP_PORT[$ck]:-}" ]; then
            if [ "${UP_LOCAL[$ck]}" == "$s" ]; then
                ERR+=("slot$s ubpu$u 重复上报连接 $a,$b: slot 设置重复")
            elif [ "${UP_PORT[$ck]}" != "$portid" ]; then
                ERR+=("ubpu$u 端口冲突 $a,$b: slot${UP_LOCAL[$ck]} 报 port ${UP_PORT[$ck]}，slot $s 报 port $portid")
            fi
        else
            UP_PORT[$ck]=$portid
            UP_LOCAL[$ck]=$s
            UP_REMOTE[$ck]=$rs
            UP_RP[$ck]=$rp
            UP_IF[$ck]=$ifname
        fi

        REF[$rs]=1
    fi
done < "$TSV"

for key in "${!PM_STATUS[@]}"; do
    IFS=, read -r _ u _ <<< "$key"
    PLANES[$u]=1
done

for s in "${!SEEN[@]}" "${!REF[@]}"; do
    INV[$s]=1
done

#--- 校验连线是否符合预期拓扑 ---
for u in "${!PLANES[@]}"; do
    for a in "${!INV[@]}"; do
        for b in "${!INV[@]}"; do
            (( a >= b)) && continue
            expected_port="${expected_topology[$a-$b]:-}"
            [ -z "$expected_port" ] && continue
            ck="$a,$u,$b"

            if [ -z "${UP_PORT[$ck]:-}" ]; then
                if [ -n "${SEEN[$a]:-}" ] && [ -n "${SEEN[$b]:-}" ]; then
                    ERR+=("ubpu$u 未配置 $a-$b 连线 (预期 port $expected_port)")
                else
                    UNKNOW+=("ubpu$u 无法验证 $a-$b 连线 (预期 port $expected_port，缺对端数据)")
                fi
                continue
            fi
            p="${UP_PORT[$ck]}"
            if [ "$p" != "$expected_port" ]; then
                ERR+=("ubpu$u 连线 $a-$b 配置错误，预期 port $expected_port，实际为 port $p")
            else
                OK+=("ubpu$u 连线 $a-$b = port $p (${UP_IF[$ck]}) √")
            fi

            lkey="${UP_LOCAL[$ck]},$u,$p"
            ru="${PM_RU[$lkey]:-}"
            if [ -n "$ru" ] && [ "$ru" != "-" ] && [ "$ru" != "$u" ]; then
                ERR+=("ubpu$u 跨平面连接 ${UP_LOCAL[$ck]} -> ${UP_REMOTE[$ck]} : 对端 ubpu $ru，预期 ubpu $u")
            fi
        done
    done
done

for ck in "${!UP_PORT[@]}"; do
    IFS=, read -r a u b <<< "$ck"
    if [ -z "${expected_topology[$a-$b]:-}" ]; then
        ERR+=("ubpu$u 未配置 $a-$b 连线 (预期 port ${UP_PORT[$ck]}")
    fi
done

for ck in "${!UP_PORT[@]}"; do
    IFS=, read -r a u b <<< "$ck"
    loc="${UP_LOCAL[$ck]}"
    remote="${UP_REMOTE[$ck]}"
    rp="${UP_RP[$ck]}"
    p="${UP_PORT[$ck]}"

    [ -z "${SEEN[$remote]:-}" ] && continue

    if [ -z "$rp" ] || [ "$rp" == "-" ]; then
        ERR+=("ubpu$u $loc -> $remote : 对端 remote-physical-port-id 为空")
        continue
    fi

    rk="$remote,$u,$rp"
    if [ -z "${PM_STATUS[$rk]:-}" ]; then
        ERR+=("ubpu$u $loc->$remote 指向端口$rp，但对端无记录 ")
        continue
    fi

    if [ "${PM_STATUS[$rk]}" != "$loc" ] || [ "${PM_RP[$rk]}" != "$p" ]; then
        ERR+=("ubpu$u 端口不对称 $loc->$remote：")
    fi
done

# --- 输出 ---
echo "=== 通过 ==="
if [ ${#OK[@]} -eq 0 ]; then echo "(无)"; else printf '%s\n' "${OK[@]}"; fi

echo
echo "=== 错误 ==="
if [ ${#ERR[@]} -eq 0 ]; then echo "(无)"; else printf '%s\n' "${ERR[@]}"; fi

echo
echo "=== 未知 ==="
if [ ${#UNKNOW[@]} -eq 0 ]; then echo "(无)"; else printf '%s\n' "${UNKNOW[@]}"; fi

[ ${#ERR[@]} -eq 0 ] && exit 1
exit 0