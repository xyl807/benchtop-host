#pragma once
#include <QtCore/qglobal.h>

#if !defined(InstrumentServer_SHARED)
#  define BENCHTOP_SERVER_API
#elif defined(InstrumentServer_EXPORTS)
#  define BENCHTOP_SERVER_API Q_DECL_EXPORT
#else
#  define BENCHTOP_SERVER_API Q_DECL_IMPORT
#endif
