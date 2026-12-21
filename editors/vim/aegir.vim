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
      \ cmd = { 'lang', 'lsp', '--stdio' },
      \ root_dir = vim.fn.getcwd(),
      \ })
  else
    autocmd FileType aegir if executable('lang')
      \ | call lsp#register_server({'name': 'aegir', 'cmd': {server_info -> ['lang', 'lsp', '--stdio']}, 'allowlist': ['aegir']})
      \ | endif
  endif
augroup END

setlocal commentstring=//\ %s
setlocal comments=://
setlocal expandtab shiftwidth=4 tabstop=4

if has('syntax') && exists('g:syntax_on')
  setlocal syntax=aegir
endif
