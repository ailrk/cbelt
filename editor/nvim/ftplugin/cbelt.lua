vim.bo.commentstring = '// %s'
vim.bo.comments = '://'

-- without the parser (make -C editor) the file is plain text, not an error
pcall(vim.treesitter.start)
