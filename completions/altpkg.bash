# bash completion for altpkg. altpkg itself knows what fits.
_altpkg() {
    local line=${COMP_LINE:0:COMP_POINT} words cut
    read -ra words <<< "$line"
    [[ $line == *[[:space:]] ]] && words+=("")
    COMPREPLY=()
    # Names of files: what bash does on its own
    [[ ${words[1]} == owner && ${#words[@]} -gt 2 ]] && return
    compopt +o default
    mapfile -t COMPREPLY < <("${words[0]/#\~/$HOME}" __complete "${words[@]:1}" 2> /dev/null | sort -u)
    # bash only replaces what comes after the last "="
    if [[ ${words[-1]} == *=* && $COMP_WORDBREAKS == *=* ]]; then
        cut=${words[-1]%=*}=
        COMPREPLY=("${COMPREPLY[@]#"$cut"}")
    fi
    [[ ${#COMPREPLY[@]} == 1 && ${COMPREPLY[0]} == *[/=] ]] && compopt -o nospace
    return 0
}
complete -o default -F _altpkg altpkg
