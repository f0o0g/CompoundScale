# Linux 单用户部署

本机实际验收环境为 Windows。下面提供 Linux 部署配置，尚未在目标云服务器执行。建议首轮只用 SSH 隧道访问，后端始终只绑定服务器回环地址。服务端工作目录为 `/opt/compoundscale`。

## 准备环境

以下以 Debian 或 Ubuntu 为例。使用具备 C++20 日历支持的编译器、CMake 3.20 以上和 Node.js 22.12 以上。依赖包含 Python venv、PostgreSQL 客户端与开发库、OpenSSL、curl、Poppler 与 bsdtar。

```sh
sudo apt-get update
sudo apt-get install -y build-essential cmake libssl-dev libpq-dev postgresql postgresql-client python3-venv poppler-utils libarchive-tools curl
node --version
npm --version
```

由部署账号放置源码并构建。传输源码时排除 `.var`、`.env`、`build*`、`web/node_modules`、`web/dist` 和 `web/.playwright`。保留 `samples`、`third_party` 和 `web/package-lock.json`。不要上传个人登录密钥、测试资料或 Windows 二进制。

```sh
cd /opt/compoundscale
sh ops/linux-build.sh
.venv/bin/python -X utf8 -m unittest discover -s tests -p '*_test.py'
```

首次使用独立服务账号与同名本地数据库时，可执行以下初始化。若已存在同名用户、库或配置，先核对其用途，避免覆盖。服务账号无需管理员权限。

```sh
sudo useradd --system --home-dir /var/lib/compoundscale --shell /usr/sbin/nologin compoundscale
sudo -u postgres createuser compoundscale
sudo -u postgres createdb --owner=compoundscale compoundscale
sudo install -m 0600 -o root -g root ops/compoundscale.env.example /etc/compoundscale.env
sudo install -m 0644 ops/compoundscale.service /etc/systemd/system/compoundscale.service
sudo systemctl daemon-reload
sudo systemctl enable --now compoundscale.service
sudo systemctl status compoundscale.service
```

配置采用本机 Unix 套接字及同名数据库角色，需数据库允许本机认证。首次连接会在本库创建 `cs` 模式、发布快照表、当前版本指针、用户状态表和可查询的行情、财报、分红、股本视图。原始批次文件与私人上传件仍留在 `/var/lib/compoundscale`。若不需要数据库，移除配置文件中的 `CS_DATABASE_URL` 后使用本地文件模式。两种模式不会自动相互迁移。

升级到 V1.0 前先备份数据库和完整数据目录，部署源码时保留 `db/migrations/`。数据库模式启动时依次运行 `001_snapshot.sql` 和 `002_portfolio.sql`，后者创建 `cs.portfolio` 表，分别保存自选与提醒、持仓账本。文件模式下这两份记录位于 `/var/lib/compoundscale/private/portfolio-watch.json` 和 `portfolio-ledger.json`。

## 全市场采集

在 `/etc/compoundscale.env` 中设置 `CS_UNIVERSE=sse_a`，这是网页和定时采集的默认范围。保留原实例，首次全市场刷新会合并原有行情并补取最多十一年的年报。不要长期设置 `CS_BATCH`。若需保留试点环境，另建独立数据目录、数据库和端口，用 `CS_UNIVERSE=pilot`。服务拒绝用试点刷新覆盖已发布的全市场批次。

检查云机能否出站访问上交所股票名单、收盘服务（`yunhq.sse.com.cn:32042`）、东方财富和中证指数文件。保留原始批次与发布快照所需空间。2026-12-25 本地首次全量核验目录约 102 MiB，另有数据库或本地快照占用。后续批次大小会随累积历史变化，应监控磁盘和数据库增长。

默认按北京时间周一至周五 18:30 和次日 02:00 检查，停服期间不会采集。任务输出位于 `/var/lib/compoundscale/batches/<任务编号>/`，可用 `journalctl -u compoundscale.service -f` 查看进度。命令行重试、年报重查与历史覆盖限制详见 [V1.0 使用说明](V1.0.md)。

## 访问与验收

从自己电脑建立隧道，替换主机名和 SSH 用户名。保留云主机的 8080、5432 入站限制。为避免与本机实例冲突，使用本机端口 18080。

```sh
ssh -N -L 18080:127.0.0.1:8080 USER@HOST
```

在本机访问 http://127.0.0.1:18080/ 。登录名为 `owner`。未显式设置密码时，登录密钥位于服务器的 `/var/lib/compoundscale/private/owner.key`。用有权限的账号在私有终端查看，不要把密钥写入工单或聊天。启用反向代理前先配置有效的 HTTPS 证书，保留 Host 头，并设置 `CS_HTTPS=1` 及对应的 `CS_ORIGIN`。

1. 先用内置长江电力两日样本对照 [核验说明](长江电力核验.md)，检查滚动、年报和历史时点。
2. 手动刷新，在「设置与任务」核对名单日期、发布版本和采集状态。在「股票筛选」检查主板、科创板、有效收盘价和各指标有值数量。总额股息率与每股派息率独立核对。对比次日自动任务及手动重复刷新，确认无重复事件。
3. 上传一份可公开的摘录，执行模拟研究。确认服务重启后原件仍可读，历史估值不受预测影响。确有真实调用需求时，再在服务器私有配置里设置密钥，检查预算，网页逐次确认发送。
4. 在隔离的测试实例按 [V0.6 使用说明](V0.6.md) 设置一条已满足的提醒，登记一笔买入。重启后核对未读数、持仓和成本，重复刷新同一批次应无新增提醒。
5. 数据源在云服务器上的访问稳定性、长期历史完整性和真实模型用量，均需在目标环境重新验证。

## 备份与恢复

建议在无进行中采集或研究请求时安排维护窗口。短暂停服后将同一时点的数据库和完整数据目录一起备份到受限位置，再恢复服务。使用新的、权限受限的备份目录保存每一版。

```sh
sudo systemctl stop compoundscale
sudo -u postgres pg_dump -Fc compoundscale > compoundscale.dump
sudo tar -C /var/lib -czf compoundscale-data.tar.gz compoundscale
sudo systemctl start compoundscale
```

命令中的备份文件包含私人内容和登录密钥，须妥善限制权限。恢复演练使用另一个空库和隔离目录，禁用自动采集，不配置真实模型密钥。验证登录、发布版本、行情行数、原始文件校验值和草稿后才考虑切换。需要保留历史版本时，用指定的完整原始批次重新发布，勿直接改写当前版本指针。

参考 [systemd 服务配置](https://www.freedesktop.org/software/systemd/man/latest/systemd.exec.html) 与 [PostgreSQL 备份和恢复](https://www.postgresql.org/docs/current/backup-dump.html)。
