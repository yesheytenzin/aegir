" Aegir syntax highlighting (source-only minimal config).
if exists("b:current_syntax")
  finish
endif

syn case match

syn keyword aegirKeyword import const struct enum extern if else while for loop do match return break continue spawn async scope select as mut requires ensures invariant decreases drop unchecked goto trait impl fn throw try catch pub
syn keyword aegirType void bool i32 i64 u32 u64 f32 f64 str chan mutex atomic
syn keyword aegirPredeclaredType Thread buf Option Result
syn keyword aegirBoolean true false

syn match aegirFloat "\<[0-9]\%(_\?[0-9]\)*\%(\.[0-9]\%(_\?[0-9]\)*\%([eE][+-]\?[0-9]\%(_\?[0-9]\)*\)\=\|[eE][+-]\?[0-9]\%(_\?[0-9]\)*\)\>"
syn match aegirInteger "\<[0-9]\%(_\?[0-9]\)*\>"

syn match aegirAttribute +@[A-Za-z_][A-Za-z0-9_]*+
syn match aegirLabel +\<[A-Za-z_][A-Za-z0-9_]*\ze\s*:\s*\%(while\|for\|loop\|do\|goto\)\>+
syn match aegirLabel +^\s*\zs[A-Za-z_][A-Za-z0-9_]*\ze\s*:+
syn match aegirFunction +\<[A-Za-z_][A-Za-z0-9_]*\ze\s*(+
syn match aegirOperator "<<=\|>>=\|->\|<<\|>>\|<=\|>=\|==\|!=\|&&\|||\|+=\|-=\|\*=\|/=\|%=\|&=\||=\|\^=\|=>\|[+\-*/%&|^~!<>=?:@]"

syn region aegirString start=+"+ skip=+\\\\\|\\"+ end=+"+ contains=aegirEscape
syn match aegirEscape +\\[ntr\\"0]+ contained

syn keyword aegirTodo TODO FIXME XXX contained
syn match aegirLineComment +//.*$+ contains=aegirTodo,@Spell
syn region aegirBlockComment start=+/\*+ end=+\*/+ contains=aegirTodo,@Spell

hi def link aegirKeyword Keyword
hi def link aegirType Type
hi def link aegirPredeclaredType Type
hi def link aegirBoolean Boolean
hi def link aegirLineComment Comment
hi def link aegirBlockComment Comment
hi def link aegirTodo Todo
hi def link aegirString String
hi def link aegirEscape SpecialChar
hi def link aegirFloat Float
hi def link aegirInteger Number
hi def link aegirAttribute PreProc
hi def link aegirLabel Label
hi def link aegirFunction Function
hi def link aegirOperator Operator

let b:current_syntax = "aegir"
