use dprint_core::configuration::{
    ConfigKeyMap, GlobalConfiguration, get_unknown_property_diagnostics,
};
use dprint_core::generate_plugin_code;
use dprint_core::plugins::{
    CheckConfigUpdatesMessage, ConfigChange, FileMatchingInfo, FormatError, FormatResult,
    PluginInfo, PluginResolveConfigurationResult, SyncFormatRequest, SyncHostFormatRequest,
    SyncPluginHandler,
};
use serde::Serialize;

/// The plugin has no options.
#[derive(Clone, Serialize)]
pub struct Configuration {}

#[derive(Default)]
struct BnJsonPluginHandler;

impl SyncPluginHandler<Configuration> for BnJsonPluginHandler {
    fn resolve_config(
        &mut self,
        config: ConfigKeyMap,
        _: &GlobalConfiguration,
    ) -> PluginResolveConfigurationResult<Configuration> {
        PluginResolveConfigurationResult {
            config: Configuration {},
            diagnostics: get_unknown_property_diagnostics(config),
            file_matching: FileMatchingInfo {
                file_extensions: vec!["json".to_string()],
                file_names: vec![],
                additive: false,
            },
        }
    }

    fn plugin_info(&mut self) -> PluginInfo {
        PluginInfo {
            name: env!("CARGO_PKG_NAME").to_string(),
            version: env!("CARGO_PKG_VERSION").to_string(),
            config_key: "bnJson".to_string(),
            help_url:
                "https://github.com/cataclysmbn/Cataclysm-BN/tree/main/tools/dprint-plugin-bn-json"
                    .to_string(),
            config_schema_url: String::new(),
            update_url: None,
            supports_range_formatting: false,
            skip_stable_format: false,
        }
    }

    fn license_text(&mut self) -> String {
        include_str!("../../../LICENSE.txt").to_string()
    }

    fn check_config_updates(
        &self,
        _: CheckConfigUpdatesMessage,
    ) -> Result<Vec<ConfigChange>, FormatError> {
        Ok(Vec::new())
    }

    fn format(
        &mut self,
        request: SyncFormatRequest<Configuration>,
        _: impl FnMut(SyncHostFormatRequest) -> FormatResult,
    ) -> FormatResult {
        let formatted = crate::format_bytes(&request.file_bytes).map_err(FormatError::new)?;
        Ok((formatted != request.file_bytes).then_some(formatted))
    }
}

generate_plugin_code!(BnJsonPluginHandler, BnJsonPluginHandler::default());
