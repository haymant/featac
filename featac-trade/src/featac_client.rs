use crate::config::FeatacConfig;
use anyhow::{Result, anyhow};
use std::process::Command;

/// Wrapper around the featac-feature C++ CLI binary.
///
/// Used to trigger indicator computation when new bars are appended
/// to the DuckDB Parquet store.  The binary reads/writes the Parquet
/// files directly — no intermediate formats needed.
pub struct FeatacClient {
    config: FeatacConfig,
}

impl FeatacClient {
    pub fn new(config: FeatacConfig) -> Self {
        Self { config }
    }

    /// Return the resolved data directory (if configured).
    pub fn data_dir(&self) -> Option<&str> {
        let d = self.config.data_dir.trim();
        if d.is_empty() { None } else { Some(d) }
    }

    /// Check whether the featac binary exists and is executable.
    pub fn is_available(&self) -> bool {
        let path = std::path::Path::new(&self.config.binary);
        path.is_file()
    }

    // ── Indicator computation ──────────────────────────────────────

    /// Recompute indicators for the given symbols between `from` and `to`.
    ///
    /// Calls: `featac indicators SYMBOLS --from FROM --to TO`.
    /// When specific indicators are configured, appends `--indicators LIST`.
    /// Otherwise computes all TA-Lib indicators.
    pub fn compute_indicators(
        &self,
        symbols: &[String],
        from: &str,
        to: &str,
    ) -> Result<()> {
        let symbols_str = symbols.join(",");
        let mut cmd = Command::new(&self.config.binary);

        cmd.arg("indicators")
            .arg(&symbols_str)
            .arg("--from")
            .arg(from)
            .arg("--to")
            .arg(to);

        // Only restrict indicator set when explicitly configured
        if !self.config.use_all_indicators() {
            let indicators_str = self.config.indicators.as_ref().unwrap();
            cmd.arg("--indicators").arg(indicators_str);
        }

        cmd.arg("--quiet");

        if let Some(ref data_dir) = self.config.resolved_data_dir() {
            cmd.env("FEATAC_DATA_DIR", data_dir);
        }

        tracing::info!("Running featac: {:?}", cmd);

        let output = cmd.output().map_err(|e| {
            anyhow!(
                "Failed to execute featac binary '{}': {}. \
                 Make sure it is built (cd .. && cmake --build build -j$(nproc)).",
                self.config.binary,
                e
            )
        })?;

        if !output.status.success() {
            let stderr = String::from_utf8_lossy(&output.stderr);
            let stdout = String::from_utf8_lossy(&output.stdout);
            return Err(anyhow!(
                "featac indicators failed (exit: {}):\nstdout: {}\nstderr: {}",
                output.status,
                stdout,
                stderr,
            ));
        }

        tracing::info!(
            "Indicators computed successfully for {} symbols ({} → {})",
            symbols.len(),
            from,
            to
        );
        Ok(())
    }

    /// Refresh all symbols — increments data since last fetch.
    pub fn refresh(&self) -> Result<()> {
        let mut cmd = Command::new(&self.config.binary);
        cmd.arg("indicators").arg("--refresh").arg("--quiet");

        if let Some(ref data_dir) = self.config.resolved_data_dir() {
            cmd.env("FEATAC_DATA_DIR", data_dir);
        }

        tracing::info!("Running featac refresh: {:?}", cmd);

        let output = cmd.output().map_err(|e| {
            anyhow!("Failed to execute featac binary '{}': {}", self.config.binary, e)
        })?;

        if !output.status.success() {
            let stderr = String::from_utf8_lossy(&output.stderr);
            return Err(anyhow!("featac refresh failed: {}", stderr));
        }

        tracing::info!("featac refresh completed successfully");
        Ok(())
    }
}
