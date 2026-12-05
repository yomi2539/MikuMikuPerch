// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <QtCore/qglobal.h>
#if defined(MMP_SDK_BUILD)
#define MMP_SDK_API Q_DECL_EXPORT
#else
#define MMP_SDK_API Q_DECL_IMPORT
#endif
#if defined(MMP_RUNTIME3D_BUILD)
#define MMP_RUNTIME_API Q_DECL_EXPORT
#else
#define MMP_RUNTIME_API Q_DECL_IMPORT
#endif
