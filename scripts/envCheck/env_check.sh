#!/bin/bash

# 颜色定义
RED='\033[0;31m'
GREEN='\033[0;32m'
YELLOW='\033[1;33m'
BLUE='\033[0;34m'
NC='\033[0m' # 无颜色

# 日志函数
log_info() {
    echo -e "${BLUE}[INFO]${NC} $1"
}

log_success() {
    echo -e "${GREEN}[SUCCESS]${NC} $1"
}

log_warning() {
    echo -e "${YELLOW}[WARNING]${NC} $1"
}

log_error() {
    echo -e "${RED}[ERROR]${NC} $1"
}

# 函数：打印状态
print_status() {
    if [ $1 -eq 0 ]; then
        echo -e "${GREEN}[OK]${NC} $2"
    else
        echo -e "${RED}[FAIL]${NC} $2"
    fi
}

# 函数：检查模块是否加载
check_module() {
    local module_name=$1
    if lsmod | grep -q "^${module_name}"; then
        echo -e "${GREEN}[OK]${NC} 模块 $module_name 已加载"
        return 0
    else
        echo -e "${RED}[FAIL]${NC} 模块 $module_name 未加载"
        return 1
    fi
}

# 函数：检查包是否安装
check_package() {
    local pkg_pattern=$1
    if rpm -qa | grep -q "$pkg_pattern"; then
        echo -e "${GREEN}[OK]${NC} 包 $pkg_pattern 已安装"
        return 0
    else
        echo -e "${RED}[FAIL]${NC} 包 $pkg_pattern 未安装"
        return 1
    fi
}

# 函数：检查文件是否存在
check_file() {
    local file_path=$1
    if [ -f "$file_path" ]; then
        echo -e "${GREEN}[OK]${NC} 文件 $file_path 存在"
        return 0
    else
        echo -e "${RED}[FAIL]${NC} 文件 $file_path 不存在"
        return 1
    fi
}

# 函数：检查服务状态
check_service() {
    local service_name=$1
    if systemctl is-active --quiet "$service_name"; then
        echo -e "${GREEN}[OK]${NC} 服务 $service_name运行正常"
        return 0
    else
        echo -e "${RED}[FAIL]${NC} 服务 $service_name 未运行"
        return 1
    fi
}

# 检查命令是否存在
check_command() {
    if ! command -v $1 &> /dev/null; then
        log_error "命令 $1 不存在，请先安装相关工具"
        return 1
    fi
    return 0
}

# 检查 UDMA 设备 (用于打流测试)
check_udma_devices_for_test() {
    log_info "检查 UDMA 设备..."
    
    # 获取所有设备信息
    local all_devices=$(urma_admin show --all 2>/dev/null)
    local total_count=$(echo "$all_devices" | grep -c "ACTIVE")
    local bonding_count=$(echo "$all_devices" | grep -c "bonding_dev_0")
    local raw_count=$((total_count - bonding_count))
    
    echo "检测到的 UDMA 设备总数: $total_count"
    echo "检测到的 bonding_dev_0 设备数量: $bonding_count"
    echo "检测到的裸设备数量: $raw_count"
    
    if [ "$total_count" -eq 23 ] && [ "$bonding_count" -eq 1 ] && [ "$raw_count" -eq 22 ]; then
        log_success "UDMA 设备数量正确 (23个，包括1个bonding_dev_0和22个裸设备)"
        return 0
    else
        log_error "UDMA 设备数量不正确"
        log_error "应为: 总共23个设备 (1个bonding_dev_0 + 22个裸设备)"
        log_error "实际: 总共$total_count个设备 ($bonding_count个bonding_dev_ dev_0 + $raw_count个裸设备)"
        return 1
    fi
}

# 获取本机IP地址
get_local_ip() {
    local ip=$(hostname -I | awk '{print $1}')
    echo $ip
}

# 裸设备打流测试
run_raw_device_test() {
    local client_ip=$1
    
    log_info "开始裸设备打流测试..."
    echo "服务器端命令: urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp --eid_idx 0"
    echo "客户端命令: urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp --eid_idx 0 -S $(get_local_ip)"
    echo ""
    
    log_warning "请在客户端执行以下命令:"
    echo "urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp --eid_idx 0 -S $(get_local_ip)"
    echo ""
    
    read -p "按回车键继续，当客户端准备就绪后，服务器将开始监听连接..."
    
    echo "等待客户端连接..."
    
    # 执行打流测试命令
    urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp --eid_idx 0
    
    if [ $? -eq 0 ]; then
        log_success "裸设备打流测试完成"
        return 0
    else
        log_error "裸设备打流测试失败"
        return 1
    fi
}

# bonding设备打流测试
run_bonding_device_test() {
    local client_ip=$1
    
    log_info "开始bonding_dev_0设备打流测试..."
    echo "服务器端命令: urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp"
    echo "客户端命令: urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp -S $(get_local_ip)"
    echo ""
    
    log_warning "请在客户端执行以下命令:"
    echo "urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp -S $(get_local_ip)"
    echo ""
    
    read -p "按回车键继续，当客户端准备就绪后，服务器将开始监听连接..."
    
    echo "等待客户端连接..."
    
    # 执行打流测试命令
    urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp
    
    if [ $? -eq 0 ]; then
        log_success "bonding_dev_0设备打流测试完成"
        return 0
    else
        log_error "bonding_dev_0设备打流测试失败"
        return 1
    fi
}

echo "开始检查鲲鹏超节点环境配置..."
echo "=========================================="

step=1
# 检查连线拓扑是否正确
(( step++ ))
echo "$step. 检查鲲鹏超节点连线拓扑:"
TOPO_SCRIPT="$(cd "$(dirname "$0")" && pwd)/check_topology.sh"
if [ -f "$TOPO_SCRIPT" ]; then
    bash "$TOPO_SCRIPT"
else
    log_warning "同目录下未找到 check_topology.sh，跳过连线拓扑检查"
fi
echo ""


# 1. 检查海思驱动模块
(( step++ ))
echo "$step. 检查海思驱动模块加载情况:"
modules=("ubfi" "ummu_core" "ummu" "ubus" "ubase" "unic" "udma" "cdma")
for module in "${modules[@]}"; do
    check_module "$module"
done
echo ""

# 2. 检查包安装情况
(( step++ ))
echo "$step. 检查包安装情况:"
packages=("libummu" "libcdma" "ubctl" "ubutils")
for pkg in "${packages[@]}"; do
    check_package "$pkg"
done
echo ""

# 3. 检查URMA内核极模块
(( step++ ))
echo "$step. 检查URMA内核模块加载情况:"
urma_modules=("ubcore" "uburma" "ubagg" "ipourma")
for module in "${urma_modules[@]}"; do
    check_module "$module"
done
echo ""

# 4. 检查URMA RPM包
(( step++ ))
echo "$step. 检查URMA RPM包安装情况:"
urma_packages=("umdk-urma-bin" "umdk-urma-lib" "umdk-urma-tools" "umdk-urma-example" "umdk-urma-devel")
for pkg in "${urma_packages[@]}"; do
    check_package "$pkg"
done
echo ""

# 5. 检查用户态so文件
(( step++ ))
echo "$step. 检查用户态so文件:"
if [ -d "/usr/lib64/urma" ]; then
    so_files=("liburma_ubagg.so" "liburma_ubagg.so.0" "liburma_ubagg.so.0.0.3" "liburma-udma.so")
    for so_file in "${so_files[@]}"; do
        check_file "/usr/lib64/urma/$so_file"
    done
else
    echo -e "${RED}[FAIL]${NC} 目录 /usr/lib64/urma 不存在"
fi
echo ""

# 6. 检查防火墙状态
(( step++ ))
echo "$step. 检查防火墙状态:"
if systemctl is-active --quiet firewalld; then
    echo -e "${RED}[FAIL]${NC} 防火墙正在运行，需要关闭"
else
    echo -e "${GREEN}[OK]${NC} 防火墙已关闭"
fi
echo ""

# 7. 检查obmm
(( step++ ))
echo "$step. 检查obmm:"
check_package "obmm"
check_module "obmm"
echo ""

# # 8. 检查内核参数
# echo "8. 检查内核参数:"
# kernel_version=$(uname -a)
# echo "内核版本: $kernel_version"

# if grep -q "pmd_mapping=100% numa_remote=nofallback,hugetlb_nowatermark,preonline crash_kexec_post_notifiers" /etc/grub2-efi.cfg; then
#     echo -e "${GREEN}[OK]${NC} 内核参数已正确配置"
# else
#     echo -e "${RED}[FAIL]${NC} 内核参数未正确配置"
# fi
# echo ""
# 8. 检查内核参数
(( step++ ))
echo "$step. 检查内核参数:"
kernel_version=$(uname -r)
echo "内核版本: $kernel_version"

# 定义 grub.cfg 路径（UEFI 启动方式）
grub_cfg="/boot/efi/EFI/openEuler/grub.cfg"

# 定义需要检查的参数列表
params=("pmd_mapping" "numa_remote" "crash_kexec_post_notifiers")
found_params=()

if [ ! -f "$grub_cfg" ]; then
    echo -e "\033[31m[FAIL]\033[0m 找不到 grub 配置文件: $grub_cfg"
else
    # 查找包含当前内核版本的 menuentry 块，提取 linux 行
    # 使用 awk 处理：匹配 menuentry 直到下一个 "}"，并捕获其中 linux 行
    linux_line=$(awk -v ver="$kernel_version" '
        /^menuentry/ { in_block=1; block="" }
        in_block { block = block $0 "\n" }
        in_block && /}/ { 
            if (block ~ ver) {
                # 提取 linux 行
                match(block, /linux[[:space:]]+[^[:space:]]+[[:space:]]+(.*)/, arr)
                if (arr[1] != "") {
                    print arr[1]
                    exit
                }
            }
            in_block=0
        }
    ' "$grub_cfg")

    if [ -z "$linux_line" ]; then
        echo -e "\033[31m[FAIL]\033[0m 未找到当前内核 $kernel_version 对应的 linux 命令行"
    else
        # 分别检查每个参数是否存在
        for param in "${params[@]}"; do
            if echo "$linux_line" | grep -q "\<$param\>"; then
                found_params+=("$param")
                echo -e "  \033[32m[OK]\033[0m 参数 $param 已配置"
            else
                echo -e "  \033[31m[FAIL]\033[0m 参数 $param 未配置"
            fi
        done
        # 汇总判断
        if [ ${#found_params[@]} -eq ${#params[@]} ]; then
            echo -e "\n\033[32m[SUCCESS]\033[0m 所有必需的内核参数已正确配置"
        else
            echo -e "\n\033[31m[FAIL]\033[0m 部分内核参数缺失，请检查"
        fi
        echo "完整 linux 命令行:"
        echo "$linux_line"
    fi
fi
echo ""




# 9. 检查dmidecode信息
(( step++ ))
echo "$step. 检查dmidecode信息:"
dmidecode_output=$(dmidecode -t 131 2>/dev/null)
if [ $? -eq 0 ]; then
    # 提取第8个和第9个数字
    eighth_byte=$(echo "$dmidecode_output" | grep -A1 "Header and Data:" | tail -1 | awk '{print $8}')
    ninth_byte=$(echo "$dmidecode_output" | grep -A1 "Header and Data:" | tail -1 | awk '{print $9}')
    
    echo "第8个数字(slotid): $eighth_byte"
    echo "第9个数字(TopologyType): $ninth_byte"
    
    # 检查TopologyType
    if [ "$ninth_byte" = "01" ]; then
        echo -e "${GREEN}[OK]${NC} TopologyType正确配置为1"
    else
        echo -e "${RED}[FAIL]${NC} TopologyType不正确，需要配置为1"
        echo "请执行: mdbctl setprop set SuperPodLabel_1_01010A bmc.kepler.Chassis.SuperPodLabel TopologyType 1"
    fi
    
    # 检查slotid
    if [ "$eighth_byte" = "FF" ]; then
        echo -e "${RED}[FAIL]${NC} slotid未配置"
        echo "请执行: mdbctl setprop set SuperPodLabel_1_01010A bmc.kepler.Chassis.SuperPodLabel LogicalSlotNumber xxx"
    elif [ "$eighth_byte" -ge 1 ] && [ "$eighth_byte" -le 8 ]; then
        echo -e "${GREEN}[OK]${NC} slotid在有效范围内(1-8)"
    else
        echo -e "${RED}[FAIL]${NC} slotid不在有效范围内(1-8)"
    fi
else
    echo -e "${RED}[FAIL]${NC} 无法获取dmidecode信息"
fi
echo ""

# 10. 检查mami内核态
(( step++ ))
echo "$step. 检查mami内核状态:"
check_module "mami_ubfabric"
check_module "mami_fmdevm"
check_module "mami_mctrlq"
check_module "mami_linkcom"
check_module "drv_auth"
check_module "xshmem"
echo ""

# 10. 检查mami服务
(( step++ ))
echo "$step. 检查mami服务状态:"
check_service "mami"
echo ""

# 11. 检查ubm服务
(( step++ ))
echo "$step. 检查ubm服务状态:"
check_service "ubm"

# 检查LCNE日志
if [ -f "/usr/local/ubm/var/log/LCNE_deploy.log" ]; then
    if grep -q "LCNE configuration check completed, service is ready" /usr/local/ubm/var/log/LCNE_deploy.log; then
        echo -e "${GREEN}[OK]${NC} ubm配置正常"
    elif grep -q "service_done result=success,ready=true" /usr/local/ubm/var/log/LCNE_deploy.log; then
        echo -e "${GREEN}[OK]${NC} ubm配置正常"
    else
        echo -e "${RED}[FAIL]${NC} ubm配置异常"
    fi
else
    echo -e "${RED}[FAIL]${NC} ubm日志文件不存在"
fi
echo ""

# 12 检查udma设备
(( step++ ))
echo "$step. 检查udma设备:"
all_devices=$(urma_admin show --all 2>/dev/null)
total_count=$(echo "$all_devices" | grep -c "ACTIVE")
bonding_count=$(echo "$all_devices" | grep -c "bonding_dev_0")
raw_count=$((total_count - bonding_count))

echo "检测到的 UDMA 设备总数: $total_count"
echo "检测到的 bonding_dev_0 设备数量: $bonding_count"
echo "检测到的裸设备数量: $raw_count"

if [ "$total_count" -eq 23 ] && [ "$bonding_count" -eq 1 ] && [ "$raw_count" -eq 22 ]; then
    log_success "UDMA 设备数量正确 (23个，包括1个bonding_dev_0和22个裸设备)"
else
    log_error "UDMA 设备数量不正确"
    log_error "应为: 总共23个设备 (1个bonding_dev_0 + 22个裸设备)"
    log_error "实际: 总共$total_count个设备 ($bonding_count个bonding_dev_ dev_0 + $raw_count个裸设备)"
fi
echo ""


(( step++ ))
echo "$step. 检查根目录是否已满"
occupy=$(df -h | grep "root" | awk '{print $5}')
echo "根目录已占用$occupy"
if [ $occupy == "100%" ]; then
    log_error "请检查根目录已满"
fi 
echo ""

(( step++ ))
echo "$step. 检查ummu和obmm驱动参数"
ubm_granule=$(cat /sys/module/ummu/parameters/ubm_granule)
mempool_allocator=$(cat /sys/module/obmm/parameters/mempool_allocator)
mem_allocator_granu=$(cat /sys/module/obmm/parameters/mem_allocator_granu)
log_info "ummu驱动参数ubm_granule=$ubm_granule"
log_info "obmm驱动参数mempool_allocator=$mempool_allocator, mem_allocator_granu=$mem_allocator_granu"
echo ""

# 检查HCOM包
(( step++ ))
echo "$step. 检查HCOM包:"
check_package "ubs-comm-lib"
check_package "ubs-comm-devel"
echo ""

# 检查UBSE包
(( step++ ))
echo "$step. 检查UBSE包:"
check_package "python3-ubs-engine"
check_package "ubs-engine"
check_package "ubs-engine-client-libs"
check_package "ubs-engine-client-devel"
echo ""

# 检查ubse服务
(( step++ ))
echo "$step. 检查ubse服务:"
check_service "ubse"
# ================================================

ubse_group=$(id ubse | grep "ubm_nuds")
if [ -z "$ubse_group" ]; then
    log_error "ubse用户组异常，ubse应在ubm_nuds群组里，请执行: sudo usermod -aG ubm_nuds ubse"
fi

echo "================================================================="
echo "                  UBSE 集群状态检查工具"
echo "================================================================="
echo ""

echo "【集群状态】 sudo -u ubse ubsectl display cluster"
echo "---------------------------------------------------------------"
sudo -u ubse ubsectl display cluster 2>&1
echo ""
echo "================================================================"

echo "                      配置检查清单"
echo "================================================================"

# ====================== 列宽定义 ======================
COL1=22
COL2=26
COL3=62

print_line() {
    printf "+%s+%s+%s+\n" \
        "$(printf '─%.0s' $(seq 1 $COL1))" \
        "$(printf '─%.0s' $(seq 1 $COL2))" \
        "$(printf '─%.0s' $(seq 1 $COL3))"
}

print_row() {
    printf "| %-${COL1}s | %-${COL2}s | %-${COL3}s |\n" "$1" "$2" "$3"
}

print_line
printf "| %-${COL1}s | %-${COL2}s | %-${COL3}s |\n" "检查项" "当前值" "备注说明"
printf "+%s+%s+%s+\n" \
    "$(printf '═%.0s' $(seq 1 $COL1))" \
    "$(printf '═%.0s' $(seq 1 $COL2))" \
    "$(printf '═%.0s' $(seq 1 $COL3))"

if [ -f /etc/ubse/ubse.conf ]; then
    IPLIST=$(grep -E '^cluster\.ipList' /etc/ubse/ubse.conf | awk -F= '{print $2}' | xargs)
    CERTUSE=$(grep -E '^cert\.use' /etc/ubse/ubse.conf | awk -F= '{print $2}' | xargs)

    print_row "cluster.ipList" "${IPLIST:-- 未配置 -}" "集群所有节点IP列表（逗号分隔），未配置则默认使用URMA通信"
    print_row "cert.use" "${CERTUSE:-- 未配置 -}" "是否启用证书（建议设置为 false）"
else
    print_row "配置文件" "不存在" "请确认 UBSE 已正确安装"
fi

if lsmod | grep -q "^ipourma"; then
    print_row "ipourma 内核模块" "已加载" "正常"
else
    print_row "ipourma 内核模块" "未加载" "【建议执行】 sudo modprobe ipourma"
fi

print_line
echo ""

# ====================== 日志智能检查 ======================
echo "【最近日志检查】 Connect failed 异常检测"
echo "---------------------------------------------------------------"

LOG_FILE="/var/log/ubse/ubse.log"

if [ ! -f "$LOG_FILE" ]; then
    echo "错误：日志文件 $LOG_FILE 不存在"
else
    # 获取最后一条 Connect failed 日志
    LAST_FAIL=$(grep "Connect failed" "$LOG_FILE" | tail -n 1)

    if [ -z "$LAST_FAIL" ]; then
        echo "✓ 未发现 Connect failed 记录"
    else
        # 提取时间戳 [2026-05-12 21:57:19.494+08:00]
        TIMESTAMP=$(echo "$LAST_FAIL" | grep -o '\[20[0-9][0-9]-[0-9][0-9]-[0-9][0-9] [0-9][0-9]:[0-9][0-9]:[0-9][0-9]\.[0-9]\{3\}[+-][0-9]\{2\}:[0-9]\{2\}\]')

        # 转换为 Unix 时间戳（秒）
        LOG_TIME=$(date -d "${TIMESTAMP:1:19}" +%s 2>/dev/null)
        NOW=$(date +%s)

        if [ -z "$LOG_TIME" ]; then
            echo "最后一条 Connect failed："
            echo "$LAST_FAIL"
        else
            DIFF=$((NOW - LOG_TIME))

            echo "最后一条 Connect failed 时间：${TIMESTAMP:1:19}（${DIFF} 秒前）"

            if [ "$DIFF" -le 30 ]; then
                echo -e "\033[31m⚠ 发现最近30秒内的 Connect failed 异常！\033[0m"
                
                # 提取线程ID（第二个 [] 中的数字）
                THREAD_ID=$(echo "$LAST_FAIL" | grep -o '\[[0-9]\{5,\}\]' | head -n 2 | tail -n 1 | tr -d '[]')
                
                echo "正在输出该线程最近100行日志..."
                echo "---------------------------------------------------------------"
                grep "$THREAD_ID" "$LOG_FILE" | tail -n 100
                echo "---------------------------------------------------------------"
            else
                echo "✓ 该异常已超过30秒，属于历史记录。"
            fi
        fi
    fi
fi

echo ""
echo "常见问题说明："
echo "1. 长时间显示 'ERROR: Failed to obtain cluster information' → 集群初始化未完成"
echo "2. 长时间显示 'ERROR: Internal error with error code xx' → ubse 进程启动中或异常"
echo "3. 正常集群应有且仅有一个 master + 一个 standby，其余为 agent"
echo ""
echo "================================================================="
echo ""


# 16. 检查ubsectl拓扑信息
(( step++ ))
echo "$step. 检查ubsectl拓扑信息:"
read -p "请输入节点数量(2或4): " node_count

if [ "$node_count" = "2" ]; then
    expected_links=2
elif [ "$node_count" = "4" ]; then
    expected_links=12
else
    echo -e "${RED}[FAIL]${NC} 无效的节点数量，请输入2或4"
    exit 1
fi

topo_output=$(sudo -u ubse ubsectl display topo -t cpu 2>/dev/null)
if [ $? -eq 0 ]; then
    total_links=$(echo "$topo_output" | grep "Total Links:" | awk '{print $3}')
    available_links=$(echo "$topo_output" | grep "Available Links:" | awk '{print $3}')
    
    echo "总链接数: $total_links"
    echo "可用链接数: $available_links"
    
    if [ "$total_links" -eq "$expected_links" ] && [ "$available_links" -eq "$expected_links" ]; then
        echo -e "${GREEN}[OK]${NC} 拓扑链接数正确"
    else
        echo -e "${RED}[FAIL]${NC} 拓扑链接数不正确，应为 $expected_links"
    fi
else
    echo -e "${RED}[FAIL]${NC} 无法获取拓扑信息"
fi
echo ""

# 检查ubsmd服务
(( step++ ))
echo "$step. 检查ubsmd服务状态:"
check_service "ubsmd"
echo ""

# 询问是否进行环境验证测试
read -p "是否要进行测试? (y/n): "
if [ "$perform_test" != "y" ] && [ "$perform_test" != "Y" ]; then
    echo "用户选择不进行测试"
    exit 0
fi

# 打流测试选择
(( step++ ))
echo "$step. 打流测试选择"
echo "=========================================="

# 询问是否进行打流测试
read -p "是否要进行UDMA打流测试? (y/n): " perform_test

if [ "$perform_test" = "y" ] || [ "$perform_test" = "Y" ]; then
    # 检查必要命令
    check_command urma_admin
    check_command urma_perftest
    
    # 检查 UDMA 设备
    if ! check_udma_devices_for_test; then
        echo "UDMA设备检查失败，无法进行打流测试"
        exit 1
    fi
    
    # 显示本机IP
    local_ip=$(get_local_ip)
    log_info "本机IP地址: $local_ip"
    
    # 询问角色
    echo "请选择当前节点的角色:"
    echo "1. Server端"
    echo "2. Client端"
    read -p "请输入选择 (1 或 2): " role_choice
    
    if [ "$role_choice" = "1" ]; then
        # 服务器端
        log_info "本机将作为服务器端运行"
        
        # 询问测试类型
        echo "请选择测试类型:"
        echo "1. 裸设备打流测试"
        echo "2. Bonding设备打流测试"
        echo "3. 两者都测试"
        read -p "请输入选择 (1/2/3): " test_type
        
        # 获取客户端IP
        read -p "请输入客户端IP地址: " client_ip
        
        # 验证IP地址格式
        if [[ ! $client_ip =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
            log_error "无效的IP地址格式: $client_ip"
            exit 1
        fi
        
        # 测试网络连通性
        log_info "测试与客户端的网络连通性..."
        if ping -c 3 $client_ip &> /dev/null; then
            log_success "网络连通性测试成功"
        else
            log_error "无法连接到客户端 $client_ip，请检查网络配置"
            exit 1
        fi
        
        # 执行测试
        case $test_type in
            1)
                run_raw_device_test $client_ip
                ;;
            2)
                run_bonding_device_test $client_ip
                ;;
            3)
                run_raw_device_test $client_ip
                run_bonding_device_test $client_ip
                ;;
            *)
                log_error "无效的选择"
                exit 1
                ;;
        esac
        
    elif [ "$role_choice" = "2" ]; then
        # 客户端
        log_info "本机将作为客户端运行"
        
        # 获取服务器端IP
        read -p "请输入服务器端IP地址: " server_ip
        
        # 验证IP地址格式
        if [[ ! $server_ip =~ ^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
            log_error "无效的IP地址格式: $server_ip"
            exit 1
        fi
        
        # 测试网络连通性
        log_info "测试与服务器端的网络连通性..."
        if ping -c 3 $server_ip &> /dev/null; then
            log_success "网络连通性测试成功"
        else
            log_error "无法连接到服务器端 $server_ip，请检查网络配置"
            exit 1
        fi
        
        # 询问测试类型
        echo "请选择测试类型:"
        echo "1. 裸设备打流测试"
        echo "2. Bonding设备打流测试"
        echo "3. 两者都测试"
        read -p "请输入选择 (1/2/3): " test_type
        
        # 根据测试类型执行相应的客户端命令
        case $test_type in
            1)
                echo "执行裸设备打流测试客户端命令:"
                echo "urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp --eid_idx 0 -S $server_ip"
                urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp --eid_idx 0 -S $server_ip
                ;;
            2)
                echo "执行Bonding设备打流测试客户端命令:"
                echo "urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp -S $server_ip"
                urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp -S $server_ip
                ;;
            3)
                echo "执行裸设备打流测试客户端命令:"
                urma_perftest send_lat -n 10 -s 2 -I 128 -d udmac0d1e2 --tp_aware --ctp --eid_idx 0 -S $server_ip
                echo "执行Bonding设备打流测试客户端命令:"
                urma_perftest write_bw -d bonding_dev_0 -K 1 -n 256 --ctp -S $server_ip
                ;;
            *)
                log_error "无效的选择"
                exit 1
                ;;
        esac
    else
        log_error "无效的角色选择"
        exit 1
    fi
else
    log_info "跳过打流测试"
fi

echo ""
echo "=========================================="
log_info "环境检查完成!"
echo ""

# 汇总检查结果
echo "检查结果汇总:"
echo "=========================================="
# 这里可以添加汇总逻辑，统计成功和失败的检查项数量

# 显示建议
echo ""
echo "建议:"
echo "1. 请确保所有[FAIL]项都已解决"
echo "2. 如果需要进行打流测试，请确保两台主机网络互通"
echo "3. 如有拓扑链接问题，请检查物理连接和配置"
echo ""

exit 0
