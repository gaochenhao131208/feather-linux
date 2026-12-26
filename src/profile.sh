# /etc/profile - Feather Linux

export PATH=/bin:/sbin:/usr/bin:/usr/sbin
export TERM=${TERM:-linux}
export LANG=C
export PS1='feather:\w# '

if [ -f /etc/motd ]; then
    cat /etc/motd
    echo
fi

alias l='ls -l'
alias la='ls -la'
alias ll='ls -l'
alias ..='cd ..'
alias info='feather-info'
# BusyBox ash runs its built-in 'dpkg' applet before PATH lookups; force our
# dpkg-lite script (use /bin/dpkg directly inside scripts).
alias dpkg='/bin/dpkg'
