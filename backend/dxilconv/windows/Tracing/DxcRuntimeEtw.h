// Event tracing exists only on Windows.
#pragma once
#define DxcRuntimeEtw_DxcTranslate_Start(...) ((void)0)
#define DxcRuntimeEtw_DxcTranslate_Stop(...) ((void)0)
#define DxcRuntimeEtw_DxcTranslate_TranslateStats(...) ((void)0)
