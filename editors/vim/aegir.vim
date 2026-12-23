" Aegir filetype + LSP wiring for Vim/Neovim (source-only minimal config).
if exists("b:did_ftplugin")
  finish
endif
let b:did_ftplugin = 1

augroup aegir_filetype
  autocmd!
  autocmd BufRead,BufNewFile *.agr setfiletype aegir
augroup END

augroup aegir_lsp
  autocmd!
  if has('nvim')
    autocmd FileType aegir lua vim.lsp.start({
      \ name = 'aegir',
      \ cmd = { 'aegir', 'lsp', '--stdio' },
      \ root_dir = vim.fn.getcwd(),
      \ })
  else
    autocmd FileType aegir if executable('aegir')
      \ | call lsp#register_server({'name': 'aegir', 'cmd': {server_info -> ['aegir', 'lsp', '--stdio']}, 'allowlist': ['aegir']})
      \ | endif
  endif
augroup END

setlocal commentstring=//\ %s
setlocal comments=sO:*\ -,mO:*\ \ ,exO:*/,s1:/*,mb:*,ex:*/,://
setlocal formatoptions-=t formatoptions+=croql
setlocal expandtab shiftwidth=4 tabstop=4

if has('syntax') && exists('g:syntax_on')
  setlocal syntax=aegir
endif
