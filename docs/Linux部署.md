# Linux 单用户部署

本机实际验收环境为 Windows。下面提供 Linux 部署配置，尚未在目标云服务器执行。建议首轮只用 SSH 隧道访问，后端始终只绑定服务器回环地址。服务端工作目录为 `/opt/compoundscale`。

## 1. 从开发电脑上传源码

以下按全新 Ubuntu 24.04、systemd、普通部署账号有 sudo 权限编写。默认使用本机 PostgreSQL，想先试用可在第 4 步选择文件模式。两种模式都由 C++ 服务提供网页和 API，无需另起前端开发服务器。

在开发电脑的项目根目录执行，全文的 `USER@HOST` 都替换为实际 SSH 账号和服务器地址。

```powershell
git status --short
git archive --format=tar.gz -o ../compoundscale-src.tar.gz HEAD CMakeLists.txt backend collector db ops samples tests third_party web
scp ../compoundscale-src.tar.gz USER@HOST:~/
ssh USER@HOST
```

`git archive` 只包含当前提交。若要部署工作区改动，请先核对并提交所需文件。此流程新建实例，不会迁移 Windows 的持仓、笔记或登录密码。

## 2. 在服务器安装依赖

以下以 Debian 或 Ubuntu 为例。使用具备 C++20 日历支持的编译器、CMake 3.20 以上和 Node.js 22.12 以上。依赖包含 Python venv、PostgreSQL 客户端与开发库、OpenSSL、curl、Poppler 与 bsdtar。

```sh
sudo apt-get update
sudo apt-get install -y build-essential cmake libssl-dev libpq-dev python3-venv poppler-utils libarchive-tools curl ca-certificates xz-utils
cmake --version
g++ --version
```

已有符合要求的 Node.js 和 npm 可跳过安装。若部署账号已安装 nvm，可执行以下命令。没有 nvm 时，也可从 [Node.js 官网](https://nodejs.org/en/download) 选择适合服务器架构的 Node.js 24 Linux 安装方式。只在构建和测试时需要 Node.js。

```sh
nvm install 24
nvm use 24
node --version
npm --version
```

## 3. 解压、构建并测试

由部署账号放置源码并构建。传输源码时排除 `.var`、`.env`、`build*`、`web/node_modules`、`web/dist` 和 `web/.playwright`。保留 `samples`、`third_party` 和 `web/package-lock.json`。不要上传个人登录密钥、测试资料或 Windows 二进制。

```sh
sudo install -d -m 0755 -o "$(id -un)" -g "$(id -gn)" /opt/compoundscale
cd /opt/compoundscale
umask 022
tar -xzf "$HOME/compoundscale-src.tar.gz" --no-same-owner
sh ops/linux-build.sh
ls -l build/compoundscale web/dist/index.html .venv/bin/python
```

脚本会创建 Python 虚拟环境、安装采集依赖、构建网页和后端，再运行 CTest、Python 单元测试及四组 Node.js 测试，含 V1.4 的离线授权与回退演练、V1.5 的单财年预测与文件恢复。确认脚本成功退出后再继续。脚本固定开启 PostgreSQL 支持，因此文件模式也需安装 `libpq-dev`。内存不足时用 `CS_BUILD_JOBS=1 sh ops/linux-build.sh` 重试。

## 4. 创建服务账号并选择存储方式

首次使用独立服务账号与同名本地数据库时，可执行以下初始化。若已存在同名用户、库或配置，先核对其用途，避免覆盖。服务账号无需管理员权限。

```sh
sudo useradd --system --home-dir /var/lib/compoundscale --shell /usr/sbin/nologin compoundscale
sudo install -m 0600 -o root -g root ops/compoundscale.env.example /etc/compoundscale.env
```

**方案 A · PostgreSQL**。保留示例配置中的 `CS_DATABASE_URL`，执行以下命令。最后一条应显示用户和数据库均为 `compoundscale`。

```sh
sudo apt-get install -y postgresql postgresql-client
sudo systemctl enable --now postgresql
sudo -u postgres createuser compoundscale
sudo -u postgres createdb --owner=compoundscale compoundscale
sudo -u compoundscale psql -h /var/run/postgresql -d compoundscale -c 'SELECT current_user, current_database();'
```

**方案 B · 本地文件**。跳过方案 A，执行 `sudoedit /etc/compoundscale.env`，在 `CS_DATABASE_URL=` 所在行前加 `#` 并保存。首次只想检查样本时，两种方案均可先设 `CS_AUTO_REFRESH=0`。

## 5. 启动服务并在服务器自检

```sh
cd /opt/compoundscale
sudo install -m 0644 ops/compoundscale.service /etc/systemd/system/compoundscale.service
sudo systemctl daemon-reload
sudo systemctl enable --now compoundscale.service
sudo systemctl status compoundscale.service --no-pager
curl -fsS -o /dev/null -w '%{http_code}\n' http://127.0.0.1:8080/
curl -i http://127.0.0.1:8080/api/v1/session
sudo cat /var/lib/compoundscale/private/owner.key
```

等待启动完成后，服务应为 `active (running)`，首页返回 `200`，未登录的会话请求返回 `401` 和「请先登录」。最后一条仅在未配置 `CS_PASSWORD` 时使用。systemd 自动创建数据目录。修改环境文件后执行 `sudo systemctl restart compoundscale`，修改服务单元后还需先执行 `sudo systemctl daemon-reload`。

配置采用本机 Unix 套接字及同名数据库角色，需数据库允许本机认证。首次连接会在本库创建 `cs` 模式、发布快照表、当前版本指针、用户状态表和可查询的行情、财报、分红、股本视图。原始批次文件与私人上传件仍留在 `/var/lib/compoundscale`。若不需要数据库，移除配置文件中的 `CS_DATABASE_URL` 后使用本地文件模式。两种模式不会自动相互迁移。

升级前先备份数据库和完整数据目录，部署源码时保留 `db/migrations/`。数据库模式启动时依次运行 `001_snapshot.sql`、`002_portfolio.sql` 和 `003_saved_screens.sql`。后两项分别创建组合与历史选股表。文件模式下请备份 `private/portfolio-watch.json`、`private/portfolio-ledger.json`、`private/screens/` 及所有被引用的 `releases/` 和分片。两种模式都要保留批次原件、`refresh-jobs.json` 和自定义交易日历。

## 全市场采集

在 `/etc/compoundscale.env` 中设置 `CS_UNIVERSE=sse_a`，这是网页和定时采集的默认范围。保留原实例，首次全市场刷新会合并原有行情并补取最多十一年的年报。不要长期设置 `CS_BATCH`。若需保留试点环境，另建独立数据目录、数据库和端口，用 `CS_UNIVERSE=pilot`。服务拒绝用试点刷新覆盖已发布的全市场批次。

云端部署请保留示例中的 `CS_CLOUD=1`，包括仅通过 SSH 隧道访问的实例。旧服务器升级时也请补上这一项。[V1.4 数据源评估](V1.4.md)会要求候选文件明确具备云端使用许可。网页候选文件上限为 10 MiB，若使用反向代理，需为 `/api/v1/source-trial` 留出 JSON 封装空间，服务端请求体上限为 11 MiB。试用原件另行保存在授权范围内的私有目录中。

检查云机能否出站访问上交所股票名单、收盘服务（`yunhq.sse.com.cn:32042`）、东方财富和中证指数文件。保留原始批次与发布快照所需空间。2026-12-25 本地首次全量核验目录约 102 MiB，另有数据库或本地快照占用。后续批次大小会随累积历史变化，应监控磁盘和数据库增长。

默认按北京时间交易日 18:30 和次日 02:00 检查，重启时核对漏跑并补查。请勿另设重复的定时采集进程。内置日历覆盖 2025 至 2027 年，超出范围需[补充有来源的交易日历](V1.2.md)。任务输出位于 `/var/lib/compoundscale/batches/<任务编号>/`，可用 `journalctl -u compoundscale.service -f` 查看进度。另见 [V1.3 原件与选股备份](V1.3.md)。

## 访问与验收

从自己电脑建立隧道，替换主机名和 SSH 用户名。保留云主机的 8080、5432 入站限制。为避免与本机实例冲突，使用本机端口 18080。

```sh
ssh -N -o ExitOnForwardFailure=yes -L 127.0.0.1:18080:127.0.0.1:8080 USER@HOST
```

在本机访问 http://127.0.0.1:18080/ 。登录名为 `owner`。未显式设置密码时，登录密钥位于服务器的 `/var/lib/compoundscale/private/owner.key`。用有权限的账号在私有终端查看，不要把密钥写入工单或聊天。启用反向代理前先配置有效的 HTTPS 证书，保留 Host 头，并设置 `CS_HTTPS=1` 及对应的 `CS_ORIGIN`。

1. 先用内置长江电力两日样本对照 [核验说明](长江电力核验.md)，检查滚动、年报和历史时点。
2. 手动刷新，在「设置与任务」核对名单日期、发布版本和采集状态。在「股票筛选」检查主板、科创板、有效收盘价和各指标有值数量。总额股息率与每股派息率独立核对。对比次日自动任务及手动重复刷新，确认无重复事件。
3. 上传一份可公开的摘录，执行模拟研究。确认服务重启后原件仍可读，历史估值不受预测影响。确有真实调用需求时，再在服务器私有配置里设置密钥，检查预算，网页逐次确认发送。
4. 在隔离的测试实例按 [V0.6 使用说明](V0.6.md) 设置一条已满足的提醒，登记一笔买入。重启后核对未读数、持仓和成本，重复刷新同一批次应无新增提醒。
5. 数据源在云服务器上的访问稳定性、长期历史完整性和真实模型用量，均需在目标环境重新验证。

保持隧道终端打开。按 Ctrl+C 只会断开隧道，服务器上的服务仍由 systemd 管理。

## 常见问题

先执行 `sudo journalctl -u compoundscale -n 100 --no-pager` 查看最近的启动和运行日志。

| 现象 | 检查方法 |
| --- | --- |
| 首页 404，会话接口返回 401 | 检查 `web/dist/index.html` 是否存在、服务账号能否读取，以及工作目录是否为项目根目录。修复后重启。 |
| 数据库连接失败 | 重跑方案 A 的 psql 检查，核对套接字目录和同名角色。已有数据时不要通过切换存储模式排错。 |
| 服务器自检成功，本机无法访问 | 在开发电脑另开终端建立隧道。若 18080 已占用，同时修改隧道左侧端口和浏览器地址。 |
| 登录返回 403 或登录后立即失效 | 直接使用 HTTP 隧道时，保持示例中的 `CS_ORIGIN` 和 `CS_HTTPS` 两行注释。 |
| 页面只有样本 | 检查自动刷新开关、出站网络和「设置与任务」中的失败原因，手动刷新后等待发布成功。 |

## API 与私有资料

可在服务环境文件中设置 `CS_DEEPSEEK_KEY` 和 `CS_TUSHARE_TOKEN`。环境变量优先于页面保存的凭据。在「设置与任务 → API 接入」测试连接，Tushare 另需勾选手动查询。仅在本机、SSH 隧道或可信 HTTPS 页面填写密钥。页面配置以明文保存在 `CS_HOME/private/integrations.json`，包括 PostgreSQL 模式。限制目录访问权限，备份同等保护。详情见 [V1.1 说明](V1.1.md)。

## 备份与恢复

文件模式下，全市场发布快照按月份、证券组和名录复用数据。备份和恢复须包含完整 `releases/` 目录及其中的 `parts/`，不应单独复制或删除分片。V1.0 的整体快照仍可直接回放。

建议在无进行中采集或研究请求时安排维护窗口。短暂停服后将同一时点的数据库和完整数据目录一起备份到受限位置，再恢复服务。使用新的、权限受限的备份目录保存每一版。

```sh
umask 077
backup_dir=$(mktemp -d "$HOME/compoundscale-backup.XXXXXXXX") || exit 1
cd "$backup_dir" || exit 1
sudo systemctl stop compoundscale
# 仅 PostgreSQL 模式执行下一行
sudo -u postgres pg_dump -Fc compoundscale > compoundscale.dump
sudo tar -C /var/lib -czf compoundscale-data.tar.gz compoundscale
sudo systemctl start compoundscale
sudo tar -tzf compoundscale-data.tar.gz > /dev/null
# 仅 PostgreSQL 模式执行下一行
pg_restore --list compoundscale.dump > /dev/null
```

命令中的备份文件包含私人内容和登录密钥，须妥善限制权限。恢复演练使用另一个空库和隔离目录，禁用自动采集，不配置真实模型密钥。验证登录、发布版本、行情行数、原始文件校验值和草稿后才考虑切换。需要保留历史版本时，用指定的完整原始批次重新发布，勿直接改写当前版本指针。

参考 [systemd 服务配置](https://www.freedesktop.org/software/systemd/man/latest/systemd.exec.html) 与 [PostgreSQL 备份和恢复](https://www.postgresql.org/docs/current/backup-dump.html)。
