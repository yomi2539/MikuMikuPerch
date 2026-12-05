// DirectXMath uses SAL annotations for MSVC static analysis.
// Non-MSVC builds require only these annotation spellings.
#pragma once
#define _In_
#define _In_reads_(n)
#define _In_reads_bytes_(n)
#define _Out_
#define _Out_opt_
#define _Out_writes_(n)
#define _Out_writes_bytes_(n)
#define _Success_(expr)
#define _Use_decl_annotations_
#define _Analysis_assume_(expr)
