#pragma once
#include <QtCore/qglobal.h>

#if !defined(InstrumentClient_SHARED)
#  define BENCHTOP_CLIENT_API
#elif defined(InstrumentClient_EXPORTS)
#  define BENCHTOP_CLIENT_API Q_DECL_EXPORT
#else
#  define BENCHTOP_CLIENT_API Q_DECL_IMPORT
#endif
