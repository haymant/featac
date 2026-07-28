#include "api/server.hpp"
#include "cli/cli.hpp"
#include "service/indicator_service.hpp"
#include "util/config.hpp"
#include "util/logging.hpp"

#include <curl/curl.h>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

void print_usage() {
    std::cout << R"(featac - Technical Indicators Service

Usage:
  featac serve [--config PATH] [--port PORT]
  featac indicators SYMBOLS --from DATE --to DATE [options]
  featac history SYMBOLS --from DATE [--to DATE] [options]
  featac symbols --list
  featac symbols --add SYMBOLS
  featac symbols --del SYMBOLS
  featac backtest MODEL_PATH --from DATE --to DATE [options]
  featac features --list
  featac features --sync

Commands:
  serve         Start REST API server
  indicators    Fetch/compute technical indicators
  history       Fetch raw OHLCV history
  symbols       Manage symbol registry
  backtest      Run backtest with LightGBM model
  features      Manage materialised features table

Options:
  --from DATE           Start date (YYYY-MM-DD)
  --to DATE             End date (YYYY-MM-DD)
  --interval INTERVAL   Candle interval: 1d, 1h, 15m (default: 1d)
  --market MARKET       Market (US, CN, JP, HK, etc.; default: auto-detect)
  --source SOURCE       Data source: yf (Yahoo) or alpaca (default: yf)
  --indicators LIST     Comma-separated indicators (default set if omitted)
  --json                Output JSON instead of table
  --csv                 Output CSV with header (ML-ready, combine with --target)
  --target DAYS         Add forward-return target column (e.g. --target 1 for next-day return)
  --refresh             Iterate all symbols and fetch missing data since last_fetch_date
  --list                List indicators or features columns (context-aware)
  --sync                Rebuild the features table from source data
  --add SYMBOLS         Comma-separated symbols to add to registry
  --del SYMBOLS         Comma-separated symbols to delete from registry
  --quiet               Suppress log output (only emit requested data)
  --config PATH         Config file path (default: config/default.json)
  --port PORT           Override server port

Backtest options:
  --benchmark SYM       Benchmark symbol (default: SPY)
  --topk K              Number of top symbols to hold (default: 5)
  --cash AMOUNT         Starting portfolio cash (default: 1000000)
  --commission PCT      Commission per trade (default: 0.001)
  --slippage PCT        Slippage per trade (default: 0.0005)

  -h, --help            Show this help
)";
}

featac::CliArgs parse_cli(int argc, char* argv[]) {
    featac::CliArgs args;
    if (argc < 2) {
        throw std::runtime_error("missing command");
    }

    args.command = argv[1];
    for (int i = 2; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--from" && i + 1 < argc) {
            args.from = argv[++i];
        } else if (arg == "--to" && i + 1 < argc) {
            args.to = argv[++i];
        } else if (arg == "--interval" && i + 1 < argc) {
            args.interval = argv[++i];
        } else if (arg == "--market" && i + 1 < argc) {
            args.market = argv[++i];
        } else if (arg == "--indicators" && i + 1 < argc) {
            args.indicators = featac::split_csv(argv[++i]);
        } else if (arg == "--json") {
            args.json_output = true;
        } else if (arg == "--csv") {
            // For backtest, --csv takes a directory path; for others it's a flag
            args.csv_output = true;
        } else if (arg == "--target" && i + 1 < argc) {
            args.target_days = std::stoi(argv[++i]);
        } else if (arg == "--quiet") {
            args.quiet = true;
        } else if (arg == "--refresh") {
            args.refresh = true;
        } else if (arg == "--source" && i + 1 < argc) {
            args.source = argv[++i];
        } else if (arg == "--list") {
            args.list_indicators = true;
        } else if (arg == "--sync") {
            args.sync_features = true;
        } else if (arg == "--add" && i + 1 < argc) {
            args.add_symbols = featac::split_csv(argv[++i]);
        } else if (arg == "--del" && i + 1 < argc) {
            args.del_symbols = featac::split_csv(argv[++i]);
        } else if (arg == "--benchmark" && i + 1 < argc) {
            args.benchmark = argv[++i];
        } else if (arg == "--topk" && i + 1 < argc) {
            args.topk = std::stoi(argv[++i]);
        } else if (arg == "--cash" && i + 1 < argc) {
            args.init_cash = std::stod(argv[++i]);
        } else if (arg == "--commission" && i + 1 < argc) {
            args.commission_pct = std::stod(argv[++i]);
        } else if (arg == "--slippage" && i + 1 < argc) {
            args.slippage_pct = std::stod(argv[++i]);
        } else if (arg == "-h" || arg == "--help") {
            print_usage();
            std::exit(0);
        } else if (arg[0] != '-') {
            if (args.command == "backtest" && args.model_path.empty()) {
                args.model_path = arg;
            } else {
                args.symbols = featac::split_csv(arg);
            }
        }
    }

    if (args.command != "serve" && args.to.empty()) {
        args.to = "2099-12-31";
    }
    return args;
}

}  // namespace

int main(int argc, char* argv[]) {
    curl_global_init(CURL_GLOBAL_DEFAULT);

    std::string config_path = "config/default.json";
    int port_override = -1;

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--config") == 0 && i + 1 < argc) {
            config_path = argv[++i];
        } else if (std::strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            port_override = std::stoi(argv[++i]);
        } else if (std::strcmp(argv[i], "-h") == 0 || std::strcmp(argv[i], "--help") == 0) {
            print_usage();
            curl_global_cleanup();
            return 0;
        }
    }

    auto config = featac::load_config(config_path);
    if (port_override > 0) config.port = port_override;
    featac::set_log_level(config.log_level);

    auto service = std::make_shared<featac::IndicatorService>();

    try {
        const auto args = parse_cli(argc, argv);
        if (args.command == "serve") {
            featac::ApiServer server(service, config);
            server.run();
        } else {
            const int rc = featac::run_cli(args, service);
            curl_global_cleanup();
            return rc;
        }
    } catch (const std::exception& ex) {
        if (std::string(ex.what()) == "missing command") {
            print_usage();
            curl_global_cleanup();
            return 1;
        }
        std::cerr << "Error: " << ex.what() << "\n";
        curl_global_cleanup();
        return 1;
    }

    curl_global_cleanup();
    return 0;
}
