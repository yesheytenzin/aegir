" Aegir filetype detection (source-only minimal config).
augroup aegir_ftdetect
  autocmd!
  autocmd BufRead,BufNewFile *.agr setfiletype aegir
augroup END
